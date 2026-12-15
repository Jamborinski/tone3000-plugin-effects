---
type: "Reference"
title: "UI testbed & snapshot tooling"
description: "The GUI acceptance path — UiTestbed modes, driving-the-plumbing rules, scenario seed landmines, TileShot goldens, menu/preset-bar pin inventories, the real-app capture standard, and the known pre-existing failures."
tags: [ui-testbed, selftests, goldens, tileshot, pins, gate-coverage]
openwiki_generated: true
generated: { by: "pi", at: "2026-12-15T15:22:43.102Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T15:22:43.102Z
sources:
  - id: openwiki-source-fb4bfa6c09fbf21185eb72ea
    resource: repo://.github/workflows/dsp-ci.yml
  - id: openwiki-source-5948a9eee91b376c2007a1e7
    resource: repo://plugin/src/effects/amphead/AmpHeadPowerTone.cpp
  - id: openwiki-source-0490e4977561f96691e5608f
    resource: repo://plugin/ui/core/AddMenuCategories.h
  - id: openwiki-source-3f6e8a6ed2edd60ef99f8565
    resource: repo://plugin/ui/testbed/CMakeLists.txt
  - id: openwiki-source-ee975be577fa0d6be4b166f3
    resource: repo://plugin/ui/testbed/fixtures/scenarios.json
  - id: openwiki-source-ec9e6d18acf30a6dc6637975
    resource: repo://plugin/ui/testbed/goldens/studioComp-shift.png
  - id: openwiki-source-f4467a9830efee42b67c6ff9
    resource: repo://plugin/ui/testbed/goldens/studioComp.png
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-ddbfab857e6d7cadc2cf06f7
    resource: repo://plugin/ui/testbed/TileShot.cpp
  - id: openwiki-source-b32de023cc88008ae01fd3d9
    resource: repo://plugin/ui/views/gallery/AddTile.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-7a63576277f11484901b94f9
    resource: repo://script/test-ui.sh
  - id: openwiki-source-837634a5d74ac9caf5504416
    resource: repo://test/src/amphead_power_tone_tests.cpp
---

# UI testbed & snapshot tooling

The GUI acceptance path. Green DspTests does **not** prove the UI links or
renders — that job belongs to the testbed under `plugin/ui/testbed/`
(`CMakeLists.txt`, built via `T3K_BUILD_UI_TESTBED=ON`).

## What it runs

UiTestbed renders the real `PluginRoot` on a fixture-driven
MockBackend/MockSession:

- `--scenario <name>` — load a scenario from the seed file.
- `--selftest` — headless assertions (ctest-integrated when the testbed
  target is ON).
- `--capture` — write 2× PNGs of the current state.
- `--compare` — diff two captures.
- `--bench` — frame-time measurement.

## Gate coverage: the selftest sits OUTSIDE the DSP gate and CI

`UiTestbed --selftest` is **not** part of `script/test-dsp.sh` and is not
referenced by any GitHub workflow — it runs via `script/test-ui.sh` (an
isolated Xvfb display, because the focus-policy tests raise a window and
grab OS keyboard focus) and the manual PR-template checkbox. Consequence:
pins that live only in the selftest **drift silently** whenever the plugin
changes. Observed instance: Amp Tremolo became the 30th effect kind while
the add-menu inventory pins still asserted 29 — the DspTests gate never
noticed because it does not run these tests. Any wave that adds, removes,
or renames a kind, category position, strip control, or menu label MUST
update the affected selftest pins in the same wave, and run
`script/test-ui.sh` before declaring green.

## Driving the plumbing correctly

Assertions must exercise the REAL plumbing, not face shortcuts:

- `Knob::driveEmit` — `setValue` is face-only (it moves the handle and
  shows a readout without emitting); drive assertions through `driveEmit`.
- `Drive::dragTo` — simulate drags end-to-end.
- Mutate the **MockBackend** and assert the real end-state, not the widget's
  idea of it.

## The scenario seed landmine

`plugin/ui/testbed/fixtures/scenarios.json` seeds localStorage values that
MUST be **strings** (`"true"`, not bool `true`) — `Host::seedPrefs`
stringifies everything, so a bool seed silently mismatches and the scenario
loads in a state nobody asked for. The file is machine-round-tripped with
`indent=1`; keep that formatting when editing.

## TileShot and the goldens

`TileShot.cpp` captures node-strip/gallery snapshots for visual review;
`--dump --size` produces strip captures (used for the Studio Delay resize
wave's before/after PNGs). The `nam.png` / `nam-shift.png` goldens are
**stale/parked** — they need human re-approval after UI changes and CI does
not check them. A known pre-existing cosmetic issue: TileShot `--strip`
teardown double-frees (exit-code noise, not a test failure).

## CycleToggle strip e2e pattern

Cycle-control strips (Clip/Supply/Link style) are pinned by a five-link
assertion chain, reference implementations in `SelfTests.cpp` (imperator
strip e2e 22/22, timotheos permutation e2e 23/23):

1. **Click** — a real mouse event via the drive helper plus an event-loop
   pump, never a direct `setProperty`.
2. **Store** — the chain state carries the new stored value (including the
   wrap-around at the last cell).
3. **Mode line** — the node mode-line text follows the click
   (`"Soft · 9V"` → `"Hard · 9V"` → `"Open · 12V"`).
4. **Paint** — the live strip is painted offscreen and pixel-probed: the
   selected cell carries the brand-yellow fill, the neighbours the bare
   track.
5. **Cross-view resync** — after switching views, the *other* view's
   strips resync from the stored values, so tile and node can never
   disagree.

Child walks over strip containers must filter by `isVisible()` — strips
ride as hidden children on the node strip, so an unfiltered count aborts
the fixture early (the echoBoost test's early-return guard once silently
skipped two later tests this way).

The 2026-12-12 NAM voicing-toggle leak fix added
`FittedStaticToggleHiddenOnNonNamBlocks`: the NAM Amp Fitted/Static toggle
must be hidden on every non-NAM block's strip (with a NAM positive control
proving the re-show path), pinning the `refreshModeLine` default-hide
contract — a visible-but-stale toggle is a clickable hazard, not just a
visual bug.

## Add-menu inventory pins: 30 kinds

The add-menu inventory is pinned in two places (`SelfTests.cpp:1293`
add-tile menu; `:1374` node-view add menu, with `expect(total == 30)`):
7 categories — Utility 2, Delays 5, Reverb 7, **Modulation 7**, Dynamics 3,
Drive 4, Amp 2 (`expectedCount[7] = {2,5,7,7,3,4,2}` at `:1340`) — with
"Amp Tremolo" at Modulation index 2 (updated 2026-12-15 from 29; Amp
Tremolo was the 30th kind). The pins are an INVENTORY, not decoration:
they assert every category's leaf count and label order against the shipped
`AddMenuCategories.h` tree. A new kind must update both pins in the same
wave (see "Gate coverage" — nothing else will catch it).

## Preset-bar visibility pins + the real-app capture standard

Five visibility pins guard the node-strip preset bar (Presets / name /
Save / Delete), each asserting all four buttons `isVisible() &&
getWidth() > 0` through a real component-tree walk (filtered by
`isVisible()`, strips ride as hidden children): AmpTremolo
(`SelfTests.cpp:5823`), JuneChorus (`:5884`, bar clear of M1/M2),
BbdChorus (`:5930`, bar + Clean toggle), TapeEcho (`:5973`, bar AND its
five routing toggles wrapped to row 2), BbdDelay (`:6026`, bar beside the
T1–T3 taps). All five were proven to fail against the broken
`refreshModeLine` state before the fix landed.

**The verification standard for UI-visibility claims is a real-app
capture** — `UiTestbed --capture` under `xvfb-run` (or the scenario
harness), with before/after PNGs. Two forms of "evidence" are NOT
accepted: (1) TileShot strip PNGs — the strip harness does not paint
preset buttons for ANY kind, shipped references included (demonstrated
2026-12-15), so their silence proves nothing either way; (2) code-parity
reasoning ("my block is byte-identical to a working reference's") — the
juneChorus reveal was byte-identical to a pattern that was itself being
squashed downstream.

## NAM Amp presence/depth selftest — the bipolar law

The `presence/depth` selftest (`SelfTests.cpp:9035`, helper `powerGain`
at `:8970`) follows the AmpHeadPowerTone **bipolar** law: noon (5,5) is
flat — Presence boosts highs at (10,5) vs (5,5) measured at 7919 Hz,
Density boosts lows at (5,10) vs (5,5) measured at 87 Hz, thresholds
+0.2/+0.1 dB. Two harness rules it encodes (fixed 2026-12-15 after the
test had been silently failing since the 2026-12-08 waves):

1. `powerGain` calls `prepare()` **AFTER** the setters — `prepare()`
   snaps live coefficients to targets (`AmpHeadPowerTone.cpp:196-201`),
   mirroring the real load path (`restoreFromValueTree`). Before the
   setters run first, the anti-pop per-sample lerp (`:153-174`, ~5 ms)
   leaves the 85 Hz density bell unconverged inside the test's 35 ms
   measurement window (the dedicated ctest suite
   `test/src/amphead_power_tone_tests.cpp` is the spec authority and uses
   a 16384-sample ≈340 ms window for exactly this reason).
2. Baselines are expressed against the noon point, never "(0,0) = flat" —
   under the bipolar law (0,0) is a FULL CUT.

The fix was test-only: the shipped DSP was verified correct (density=10
measured +10.9 dB at 87 Hz; noon exactly flat).

## Known pre-existing failures and pinned quirks (owner decisions pending)

- **Chain routing "Branch here" group — 3/6 fail, pre-existing at HEAD.**
  The test hardcodes the amp tone title `"'02 Vox AC30/6 Top Boost"`
  (`SelfTests.cpp:3285`) while the seed fixture renamed it to
  `"'02 Chime Combo Brilliant"` (`fixtures/scenarios.json:13`, commit
  `4d4b098d`) — the tile lookup finds nothing, producing "no routing dot"
  ×2 plus an empty-expect cascade. The group's second `beginTest`
  ("Merge here…") never runs because the first one early-returns. Proven
  pre-existing by a clean-HEAD worktree reproduction (identical failures
  without any uncommitted change); blast radius is the testbed harness
  only — the shipped routing code is intact. Disposition pending: re-pin
  the test's titles to the shipped fixture, or restore the fixture titles.
- **`addLeafLabel` "Cabinet" fall-through.**
  `plugin/ui/views/gallery/AddTile.cpp:41-43` returns `"Cabinet"` for any
  kind without an explicit case — tapeEcho, rackDelay, juneChorus, and
  bbdChorus have none, so the gallery add menu literally shows "Cabinet"
  for four non-cabinet kinds. Pre-existing; the menu pins now assert the
  fall-through labels deliberately. A label-fix wave (correct names + pin
  updates together) awaits an owner decision.

## Former pre-existing failure, now green

The DragScroller menu-count check (Uni-Mod leaf count) used to fail at
HEAD; it passes as of the strip wave (full `script/test-ui.sh` exit 0,
zero failed lines). If it ever fails again, treat the expected-leaf
constant and the leaf list as the two suspects and fix the constant or
the list deliberately — never as a side effect of unrelated UI work.
