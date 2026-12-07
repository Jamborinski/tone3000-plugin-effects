---
type: build-and-ops
title: DSP test suite (DspTests)
description: The GoogleTest suite under test/ that compiles the real plugin sources against shipped fixtures — the tiered sharded ./script/test-dsp.sh regimes (default green functional tier, opt-in --bench, now-empty --known-bad), the per-case split convention, the gtest silent-0 comma-filter trap, the fixture set, the flake-triage rule, and the GUI-exclusion fact that shapes UI-fix proof standards.
tags: [testing, dsp-tests, googletest, fixtures, script]
sources:
  - id: openwiki-source-ea70eb6c045047448e446296
    resource: repo://.gitignore
  - id: openwiki-source-6c72f2be6bf89ccc6f2c645f
    resource: repo://docs/tickets/juce-e2e-suite-draft.md
  - id: openwiki-source-c80500302f4c953f647993ed
    resource: repo://docs/tickets/plate-dat-rebuild-draft.md
  - id: openwiki-source-3fd56d4ac6cdcd53aebd94bb
    resource: repo://plugin/src/effects/rackreverb/reverbbuffer.cpp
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
  - id: openwiki-source-9122ffeb8c7fc8e2457955ce
    resource: repo://test/src/effect_tests.cpp
  - id: openwiki-source-0368da5a39fa50284e393846
    resource: repo://test/src/plate_family_tests.cpp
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
  - id: openwiki-source-57fef3bfb9863fff1d6f6663
    resource: repo://test/src/spring_conv_compare.cpp
  - id: openwiki-source-772b9af726ffc9290c13d3d6
    resource: repo://test/src/studio_delay_audit_probe.cpp
  - id: openwiki-source-7d12488e442d24bacbfd43bf
    resource: repo://test/src/studio_delay_sonic_probe.cpp
  - id: openwiki-source-f7314a6753252640f3c29f89
    resource: repo://test/src/studio_delay_tests.cpp
generated: { by: "pi", at: "2026-12-06T06:54:19.032Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:03:07.360Z
---

# DSP test suite (DspTests)

TONE3000's DSP correctness lives in the GoogleTest suite
(`test/`), built as the `DspTests` target. It is the fast iteration loop for
every audio-side change — GUI sources are **not** compiled here (see the
real-source rule below and `/openwiki/systems/ui/`).

## Running it

The canonical entry point — one script, documented tiers, no tribal knowledge:

```bash
./script/test-dsp.sh                       # DEFAULT: full functional suite minus the
                                           # benchmark + known-bad tiers → expect 0 failures;
                                           # SHARDED by default (--jobs auto = 6 parallel
                                           # unit shards, ~90-105 s wall)
./script/test-dsp.sh --jobs 1              # DEFAULT sequential (one process, the pre-shard
                                           # behavior); --jobs N caps shard count at N
./script/test-dsp.sh --quick 'UniModTest.*' # affected suites (free-form gtest patterns);
                                           # the exit code reflects the named suites.
                                           # (The old AllParamsSweep report-only special
                                           # case ended with the fix wave 2026-12-05: the
                                           # sweep's 21 per-kind
                                           # SweepKind*EveryParamIsLive tests are
                                           # default-tier and gate automatically.)
./script/test-dsp.sh --bench               # opt-in benchmark tier (43 tests): perf budgets,
                                           # CPU benches, diagnostic/artifact harnesses
./script/test-dsp.sh --known-bad           # the quarantined legacy tests only (fix-wave
                                           # tool). The tier is EMPTY as of the fix wave
                                           # 2026-12-05: the mode reports "tier empty" and
                                           # exits 0 (nonzero exit was expected only while
                                           # quarantined tests sat in the list).
./script/test-dsp.sh --all-extra           # both extra tiers together
./script/test-dsp.sh 'DelayTest.*'         # free-form gtest filter passthrough (unchanged)
```

`script/test-dsp.sh` is the whole recipe: configure the build directory if it
does not exist, `cmake --build ... --target DspTests`, then run the `DspTests`
binary (with the staged-toolchain `LD_LIBRARY_PATH`) per the mode above. The
benchmark and known-bad lists live in the script as per-test arrays with a
reason comment each (fix wave moves each greened test back individually).
Every mode pre-counts its filter (`--gtest_list_tests`) and parses the run log
for the silent-0 trap, failing loudly if a filter would run nothing.

**Sharding (2026-12-05 shard wave; test-granular since the split wave).**
Only the DEFAULT mode shards: N parallel `DspTests` processes, each a positive
unit-group filter (`SHARD_PLAN` in the script) minus both tier lists. A plan
unit is EITHER a suite name (packed whole) OR a full `Suite.Test` name; suites
whose default-tier weight exceeds a ~30 s bin target pack at TEST granularity
(`SHARD_TEST_GRANULAR_SUITES`: `StudioCompProbeTest` — its mode-param table is
8 per-mode TESTs — and `AllVoicesBothSpaces/StudioReverbSweep` — 144 per-cell
TESTs — and `AllParamsSweep` since the fix wave, whose 21 per-kind
`SweepKind*EveryParamIsLive` tests pack individually — and since the
2026-12-05 sweep-split wave, RackReverb's kind packs as 21 per-mode TESTs
(`SweepKindRackReverbMode00..20EveryParamIsLive`, sharing the sweep body via
`sweepKindMode`/`sweepKindModeAxis` so the other 20 kinds run literally the
same code). Bins are LPT-packed
(longest unit into the lightest bin) from the measured per-test weights of a
sequential run. Current plan (2026-12-05 sweep-split wave): **1215 tests**. The preceding
plan (fix wave + noise-off pins) was 1195 tests / 825.1 s
summed / 301 units → bin 1 = 202.5 s (the single indivisible
`SweepKindRackReverbEveryParamIsLive` unit — the 21-mode full-coverage sweep —
sets the wall floor) + 5 bins at ~124.5 s. The sweep-split wave replaced that
aggregate with the 21 per-mode TESTs: the heaviest indivisible unit dropped
202.5 s → **30.7 s** and the sequential-weight packing floor 202.5 s →
**144.1 s** (default tier 1215 = 1258 − 43 bench, binary-verified).
Absolute-wall A/B is pending a quiet machine: the split wave's gated runs
measured 232–237 s wall under ~1.55× machine contention versus the old
quiet-machine ~205 s figure, so the packing floor is the stable comparison
metric. The pre-fix-wave plan was 6 ×
68.8 s (split wave: 1165 tests / 412.9 s / 276 units, floor `DatGuards` ~29 s);
the sweep's ~360 s re-entering the default tier is the whole delta. `--jobs
N|auto` (default `auto` = 6, capped at the detected suite count); `--jobs 1`
is the old sequential run (fix-wave measured: 825.7 s wall). Sharding was made safe by design when the quarantine wave moved
the µs-level CPU-guard flake class to the benchmark tier; this wave moved two
more tests there (`IrBlockSizeTest.IrCpuDoesNotScaleWithPromisedMaxBlockSize` —
the last 3× relative timing guard in default — and
`RetroReverbTest.CalibrateReferencePresets`, a 21.5 s `SUCCEED()`-only table
printer), leaving default = 1165 tests / bench = 43 after the split wave.
Per shard the silent-0 trap applies (pre-count + "Running 0 tests" log parse), shard exit codes
aggregate (any failure → nonzero overall), and a per-shard wall-time table
prints at the end. Staleness is auto-detected at TEST granularity: the plan's
units are expanded against the binary's default-tier test list; any drift
(missing, extra, or duplicated coverage) repacks via --auto-pack (alphabetical
round-robin, granular suites expanded to their individual tests) instead. A suite that flakes under
parallel load gets pinned via `SHARD_SERIAL_EXTRA` (own sequential process)
rather than loosened. All other modes (`--quick`/`--bench`/`--known-bad`/
passthrough) stay sequential — they are targeted runs.

Env: `T3K_TEST_BUILD_DIR` overrides the build directory (default `build`;
use your own dir when other waves are running); `T3K_TEST_DIAGNOSTICS=1`
restores the verbose diagnostic tables inside default-run tests (e.g.
AmpHeadToneReport's per-band sweep) — guards are asserted either way.

You can also run the binary directly:

```bash
LD_LIBRARY_PATH=<stage lib dir> ./build/test/DspTests_artefacts/Release/DspTests 'DelayTest.*'
```

Full-suite runs took ~14 min sequentially under load before the 2026-12-05
shard wave (~90-105 s sharded at the default `--jobs 6`); per-wave work uses
isolated build directories and targeted filters, with the full suite as the
end-of-batch gate.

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

| Effect | Test file(s) | TEST count (2026-12-05, post fix-wave) |
| --- | --- | --- |
| Rack Delay | `rack_delay_tests.cpp` | 71 |
| Studio Chorus | `studio_chorus_tests.cpp` | 40 |
| BBD Delay | `bbd_delay_tests.cpp` | 43 |
| UniMod | `uni_mod_tests.cpp` + `uni_mod_drama_probe.cpp` | 30 + 8 |
| Rack ReVerb | `rack_reverb_tests.cpp` | 28 |
| Studio Delay | `studio_delay_tests.cpp` | 16 |
| BBD Chorus | `bbd_chorus_tests.cpp` | 25 |

(Counts moved during the 2026-12-05 split + fix waves: UniMod +2 from the
level-law split, BBD Delay +8 and BBD Chorus +13 from the per-knob splits,
Rack ReVerb +1 from `RackReverb.NoiseFloorBlendIsLiveAtCoarseDetents`, +1
from `RackReverb.NoiseKnobOffGeneratesNoNoise` (the noise-off user-spec
wave), Rack Delay +1 from `RackDelayTest.NoiseKnobOffGeneratesNoNoise`
(the same spec applied to rackDelayNoise).)

`uni_mod_drama_probe.cpp` is the house diagnostic-probe style: sweep tables
go to `std::cout`, the asserted drama guards pin the tuned character
(notch depth, sweep ratio, throb depth, feedback-sweep behavior) so it
cannot regress silently. `all_params_sweep_tests.cpp` carries the
kind-by-kind liveness sweep — since the fix wave 2026-12-05 (task #32) one
TEST per effect kind (`AllParamsSweep.SweepKind<Kind>EveryParamIsLive`, 21
tests replacing the one 359.5 s aggregate `EveryEffectParamIsLive`),
including toggle params via a per-kind `toggleParam` spec — the single
standing gate that catches dead knobs and dead buttons at the param level.
The aggregate's original catch, the `RackReverb:rackReverbNoise` "dead knob",
was re-derived as wired-but-sub-floor at the default 24-bit detent (the
dither-blend delta rides `ditherAmp = 0.5/levels` ≈ 3e-8 there); the sweep now
companion-sweeps it at the 8-bit detent and the seeded pin
`RackReverb.NoiseFloorBlendIsLiveAtCoarseDetents` measures the per-detent
table.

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

The default run (`./script/test-dsp.sh`) expects **ZERO failures** — a green
baseline, and as of the **fix wave (2026-12-05, task #32) the known-bad tier
is EMPTY**: all seven quarantined legacy tests were greened and returned to
the default tier.
- `AllParamsSweep.EveryEffectParamIsLive` — the dead-knob catch was
  re-derived (wired, sub-floor at the 24-bit default detent; see the sweep
  section) and the aggregate was reborn as 21 per-kind
  `SweepKind*EveryParamIsLive` tests.
- `PlateComb.OtherModesStayBitIdentical` — fingerprint pins re-measured
  against the current engine (drift ≤ 1.8e-4 relative since the 2026-07-10
  bake; law unchanged, 1e-9 tolerance kept).
- `PlateFamily.DecayLawAcrossTheFamily` — re-pointed at the in-repo EMT 140
  family captures (`research/ir-refs/EMT140/`); the monotone longer=darker
  law holds unchanged.
- `ReverbQuality.TableBaseline_SixModes` — the six reference IRs re-pointed
  at the identical in-repo `research/ir-refs/` captures (spring row: Nevo
  BX15 Stereo 2.0s, the closest in-repo spring IR).
- `SpringCompare.ConvVsAlgo` / `FullFamily` / `NoiseBurst` — re-pointed at
  the in-repo BX15 spring captures and given measured gross-regression
  guards (the laws were print-only diagnostics; the algo spring is not a
  close spectral match to the real captures — measured distances 82.6 dB
  max-band / 44.7 dB / 29.0 dB RMS, pinned with margin).

Pure CPU/perf-budget tests and diagnostic artifact harnesses live in the
**benchmark tier** (`--bench`; opt-in diagnostics). With the known-bad tier
empty, **any failure in the default run is instantly meaningful.**

**Triage rule for any non-quarantined failure: re-run it in isolation.**
Isolated pass = load flake (e.g.
`WaveChain.StateSaveRestorePreservesWaveFields` flakes under full-suite load);
isolated fail = real regression — stop and fix before shipping.
Watch-item history (CLOSED 2026-12-05): the build-#3 NaN reports on
`ConvolutionReverb.ModTapSmoothingLaw` and
`ConvolutionReverb.TwoFreshEnginesSameModLayer` were root-caused to TEST
DATA, not the engine — `ClickyCombIr` normalized an IR over an
uninitialized `AudioBuffer` with only ~18 of 4096 samples per channel
written, so dirty-heap gap bytes rescaled or NaN-poisoned the IR depending
on allocator state. Fixed with `ir.clear()` plus the heap-independence pin
`ConvolutionReverb.ClickyCombIrGapsAreSilence` (poison-churn -> finite,
gaps exactly 0.0f, energy == 0.125^2, FNV-1a hash identical across churn
patterns); the engine was exonerated by ASAN/UBSAN/MALLOC_CHECK negative
controls. Full story: `/openwiki/systems/ir-convolution.md`.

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
`script/test-dsp.sh` now enforces this automatically: every mode pre-counts
its composed filter and fails loudly on a zero selection (tier-name drift is
caught before any render).

## Suite size

The suite grows with features — **1177 tests as of commit `3f497ad`
(2026-12-05**, the UniMod + multi-family wave closeout; 1176 ran in the
consolidated build #3 gate**)**; after the 2026-12-05 shard wave's tier moves
the default run gated 1127 (1122 pass + 5 standing EMT140 skips), and the
2026-12-05 split wave lifted it to **1165** (1160 pass + the same 5 EMT140
skips): five aggregate long-runners became per-case TESTs (−5 old names,
+42 new — see the convention below) plus one new convolution guard from the
IR wave. The **fix wave (2026-12-05, task #32)** emptied the known-bad tier:
the default run now selects **1193** (1188 pass + the same 5 EMT140 skips),
and the 2026-12-05 **noise-off wave** lifted it to **1195** (all green: both
new `NoiseKnobOffGeneratesNoNoise` pins pass); the same day's
**sweep-split wave** lifted it to **1215** (the RackReverb sweep aggregate
replaced by 21 per-mode TESTs, −1 +21) —
arithmetic: 1166 pre-wave default (1165 split-wave baseline + the conv-wave
`ClickyCombIrGapsAreSilence` pin; the quarantined aggregate was never in the
default tier) + 21 per-kind `SweepKind*EveryParamIsLive` (replacing the one
removed aggregate `EveryEffectParamIsLive`) + the 6 greened legacy laws
returning (`PlateComb.OtherModesStayBitIdentical`,
`PlateFamily.DecayLawAcrossTheFamily`,
`ReverbQuality.TableBaseline_SixModes`, `SpringCompare.ConvVsAlgo`,
`SpringCompare.FullFamily`, `SpringCompare.NoiseBurst`). `--bench` runs
**43**. History lower bounds: 1024 at `2d0de5b`
(2026-12-01), 511 through the T-DAT-001 era and the repo-organization
reorg, 487 at the R2 final cut (2026-10-15). A count here is a lower-bound
snapshot — **never assert a stale total on a red run**; check the build RC
and that the test names you expect actually ran.

**Per-case split convention (2026-12-05 split wave).** Long aggregate tests —
one TEST looping over modes, knobs, or grid cells — are split into per-case
TESTs so a failure names the dead case and the shard packer can distribute
the pieces. The loop body moves into a file-local helper (`runModeParamTable
(mode)`, `runModeBounded(mode)`, `runKnobMovesTheSound(knob)`,
`runBbdDelayKnobLiveness(knob)`, `runModeLevelLawForProbe`, …) and each TEST
is a one-line call with the case in its name (`ModeParamLiveInertTableOpto`,
`ClarityKnobMovesTheSound`, `TimeKnobIsLiveAndMeaningful`, …). Assertions and
margins stay IDENTICAL to the pre-split test — only the distribution changes —
and each piece keeps its boundedness guards plus one table-print line per cell
(tables to `std::cout`, guards to `EXPECT_*`; failure messages name the case).
The splits: `StudioCompProbeTest.ModeParamLiveInertTable` → 8 per-mode TESTs
(the trailing Mix-inert re-render loop was dropped: the main loop's p==6 cell
already pins it), `StudioCompressorTest.AllModesBoundedFinite` → 8 per-mode,
`UniModChain.ModeLevelLawWithinThreeDbAtDefaults` → `ModeLevelLawPerProbe` +
per-mode knob-grid no-clip TESTs, `BbdChorusTest.EveryKnobMovesTheSound` → 14
per-knob, `BbdDelayTest.AllKnobsAreLiveAndMeaningful` → 9 per-knob.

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
