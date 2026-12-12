---
type: "Reference"
title: "UI testbed & snapshot tooling"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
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
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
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

## Former pre-existing failure, now green

The DragScroller menu-count check (Uni-Mod leaf count) used to fail at
HEAD; it passes as of the strip wave (full `script/test-ui.sh` exit 0,
zero failed lines). If it ever fails again, treat the expected-leaf
constant and the leaf list as the two suspects and fix the constant or
the list deliberately — never as a side effect of unrelated UI work.
