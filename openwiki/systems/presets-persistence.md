---
type: "Reference"
title: "Presets & persistence"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-14T01:57:30.796Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-14T01:57:30.796Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
  - id: openwiki-source-bd253121a6a1c6a2e64a23d4
    resource: repo://plugin/include/PresetStore.h
  - id: openwiki-source-e6ddc64cd6088d75af275ee4
    resource: repo://plugin/src/effects/rackdelay/RackDelay.cpp
  - id: openwiki-source-a30eb182b4a0f7aa927011d0
    resource: repo://plugin/src/effects/tapeecho/TapeEcho.cpp
  - id: openwiki-source-ab1cc8d3eb10c9b8a9b82fc7
    resource: repo://plugin/src/PresetStore.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-23775c3de52f3ab95a13cb8b
    resource: repo://README.md
  - id: openwiki-source-10b822418c7692c2134a47f4
    resource: repo://resources/factory-presets/Dual%20Orange%20Merge.t3kpreset
  - id: openwiki-source-09037f2fb6effc007cf36946
    resource: repo://test/src/factory_preset_tests.cpp
  - id: openwiki-source-95d19d59abc2626104f1ad90
    resource: repo://test/src/state_size_tests.cpp
---

# Presets & persistence

How TONE 3000 stores state, ships factory presets, and keeps old preset
files loadable after engine changes.

## Factory presets (filename = sanitized display name, stable ids)

The shipped presets live in `resources/factory-presets/*.t3kpreset`.
The de-branding rename pass (77284688) was superseded for the shipped
presets by later factory-preset refreshes (76e7ffd0, 67dfd111): current
filenames/display names carry brand strings again (not restated here —
brand-free wiki law; see the parked known state below). The ids are the
stable factory uuids, preserved across renames.

Gated by `FactoryPresetTest.ShippedPresetsAreSlimAndLoadOffline`
(`test/src/factory_preset_tests.cpp:49`) — it walks every shipped preset
and asserts: v2 header framing (never v1 — shipped files are
regenerated, not migrated lazily), `header.id` is the stable factory
uuid and ≠ the filename stem, the filename is exactly
`sanitizeStem(header.name)` (filename = sanitized display name), header
and body agree on id+name, and every preset stays slim and loads fully
offline.

## The dual-key persistence fallback (the law)

When a param is renamed, old preset files must still load. The
established precedent (ProcessorState.cpp:1121-1125; the write side is
:566):

```cpp
getProperty("fetSag", getProperty("fetTimeWarp", 0.0))
```

**Write the new key; read new-then-old, same range.** The `lfoWave`
rename followed the same pattern via its legacy/v2 store mapping
(`lfoWaveV2FromStore` / `lfoWaveLegacyFromStore`, ProcessorState.cpp:703-704
and :1143-1144). Any param rename must ship with its
dual-key read, not a silent break of user presets.

## Rack Delay mode axis + ping-pong (mode-wave params)

The Rack Delay mode wave appends two params to the save contract:
`rackDelayMode` (int 0..8 = `RackDelay::kNumModes`, append-only — values
are never renumbered; the display-only Crunch→Grit rename leaves index 8
and the `kCrunch` identifier untouched) and `rackDelayPingPong` (0/1).
Both default to 0 on every default-seeding surface and are clamped on
every load path:

- `plugin/include/ChainBlock.h:1238,1245` fields + `:1257` `rackDelayParams()`
  positional append; `:1302-1317` the wrapper-side smoothed per-mode trim
  gain (`rackDelayModeTrimGain` over `kRackDelayModeTrimDb`, mode index
  clamped) — per-mode level parity lives in the WRAPPER so engine renders
  stay digest-pinned.
- `plugin/src/ProcessorState.cpp:469-470` save; `:1053-1054` load with
  `juce::jlimit` clamps.
- `plugin/src/ProcessorChain.cpp:2018` row default, `:2421` copy, `:2910`
  property push, `:3569`/`:3595` both discrete-param lists, `:4395-4406`
  setter chain.
- `plugin/ui/model/ChainState.cpp:390-392` parse with clamp.

**Restore invariant:** per-mode entry fidelity seeds (vintage for
Standard/Tape/BBD/Grit, hi-fi for Smooth/Drift/Doubler/FET/Opto) fire only
on LIVE mode-change edges (`RackDelay.cpp:63-91`, the `lastMode_` latch).
The restore funnel `RackDelay::setParamsFromState` (`RackDelay.cpp:23-30`)
pre-syncs `lastMode_` before calling `setParams`, so loading a saved state
never fires an entry preset; the `ProcessorChain` `rackDelayMode` setter
mirrors the fidelity fields only on a live into-mode transition
(`ProcessorChain.cpp:4405-4406`).

## TapeEcho mode axis + ping-pong (mode-wave params, 2026-12)

TapeEcho gained the same two-axis contract in one wave: `tapeEchoMode`
(int 0..8 = `TapeEcho::kNumModes`; Standard/Warped/Doubler/Dirty/Chrome/
Spliced/Pump/Clean/Warm; append-only — never renumbered) and
`tapeEchoPingPong` (0/1). The engine `TapeEcho::Params` positional order
ends `[..., width, detune, mode, pingPong]` (mode appended first, then PP;
the double→int packer entry uses the `static_cast<int>` idiom). Defaults
are triple-consistent (0 everywhere) and every load path clamps with
`jlimit`:

- `plugin/include/ChainBlock.h:1008-1009` fields; `:1010-1024`
  `tapeEchoParams()` positional append + ORDER comment; `:1341-1363`
  `kTapeEchoModeTrimDb` (surgical law: every entry exactly 0 or ≤ −3 dB;
  the shipped table trims only Chrome at −4.0 dB) + `kTapeEchoTrimTauSec
  = 0.05`; `:1368-1390` the smoothed `tapeEchoModeTrimGain` /
  `processTapeEchoModeTrim` (mode index clamped).
- `plugin/src/ProcessorState.cpp:363,366` save; `:922,925` load with
  jlimit clamps; `:1306` engine push via `setParamsFromState` (see the
  restore invariant below).
- `plugin/src/ProcessorChain.cpp:1931-1932` row defaults, `:2332-2333`
  copy, `:2823-2824` property push, `:3575`/`:3601` both whitelist lists
  (mode + PP are one-shot discrete picks), `:4107-4117` the mode setter
  (clamp → `intoMode` edge → entry-seed mirror onto the block fields),
  `:4153-4157` the PP setter (plain `(value >= 0.5) ? 1 : 0` — PP has no
  latch and no seed interaction).
- `plugin/ui/model/ChainState.h:250-251` ChainItem fields;
  `plugin/ui/model/ChainState.cpp:269-275` parse with clamp.

**Restore invariant (TapeEcho):** per-mode entry seeds fire only on LIVE
mode-change edges — `TapeEcho.cpp:218` checks `modeChanged` against the
`lastMode_` latch, applies `applyEntrySeed` (`TapeEcho.h:148`), and updates
the latch AFTER the check (`TapeEcho.cpp:237`). The restore funnel
`TapeEcho::setParamsFromState` (`TapeEcho.cpp:420-424`, declared
`TapeEcho.h:212-215`) pre-syncs `lastMode_` before calling `setParams`, so
loading a saved state (or a DAW program change) never fires an entry seed,
and same-mode reselect never refires. Before this wave TapeEcho had no
latch and the ProcessorState push used plain `setParams`.

**Wrapper-side parity:** the per-mode trim gain is applied post-engine /
pre-mix in `plugin/src/Processor.cpp:1890-1891`, with snap-on-prepare at
`:803-805` (a created/restored block starts at its own mode's level). The
engine renders stay digest-pinned — Standard's golden digest `0x528B23C4`
(test/src/tape_echo_tests.cpp) must not move under any mode/PP work, and
PP-off is bit-identical to the pre-PP engine (pinned by
`TapeEchoPingPongTest.OffIsGoldenDigest`).

## Per-kind UI presets — the tapeEcho branch

A second, independent preset layer sits under the chain-level `.t3kpreset`
system: the per-effect-kind UI preset system (`t3k::presets` —
`plugin/include/PresetStore.h:13-31` data shape, `plugin/src/PresetStore.cpp:7-58`
JSON persistence, one file per kind at `<appdata>/<kind>Presets.json`, no
versioning/schema). TapeEcho joined it in the mode wave:

- **Factory table** (`presetFactoryTable`, `plugin/ui/views/nodeview/NodeView.cpp:4243`):
  the tapeEcho branch (`:4471`) ships two presets — **Fresh** (clean new
  tape: age 0, noise 0, hum 0, wow 0.15, treble 0.6) and **Vintage** (worn
  transport: age 2, noise 0.5, hum 1, wow 0.5, treble 0.35) — each carrying
  ALL tape params with `tapeEchoMode` FIRST (the mode key leads because the
  ProcessorChain mode setter can re-seed on a live transition — the
  ocean/spring precedent) and `tapeEchoPingPong` LAST (`:4519`; PP has no
  latch, so its order is free).
- **Capture** (`presetCapture`, `NodeView.cpp:4093`): the tapeEcho branch
  (`:4185`) captures the same key order — mode FIRST (rackReverbVint-first
  rule: every field is captured AFTER the latch key so recall overwrites
  any re-seed), PP last (`:4223`).
- **Visibility:** `refreshModeLine` hides the four preset buttons by
  default and the shared reveal branch never sees tapeEcho (it has its own
  earlier branch at `:2021`), so the tapeEcho branch reveals
  presetB/presetNameB/savePresetB/deletePresetB itself (`:2071-2084`,
  `updatePresetButtons()`). Note `openPresetMenu` early-returns when the
  factory table is empty — a kind needs at least one factory preset for the
  bar to function at all.
- **User persistence:** saved user presets land in `tapeEchoPresets.json`
  automatically. Per-kind presets carry NO save-contract obligations —
  they are free-form name→double maps applied through `setBlockParam`, and
  missing keys on old files are simply never applied. The contract-bearing
  values for this effect are the `tapeEchoMode`/`tapeEchoPingPong` ints
  above, not the preset files.

## Known state: embedded toneJson brand metadata (parked)

The factory presets' embedded `toneJson` model metadata still contains
brand strings (amp/gear names inside the tone-model data), and after the
factory-preset refreshes (76e7ffd0, 67dfd111) the shipped presets'
filenames/display names carry brand strings as well. This is a
**parked user decision** — scrubbing it risks breaking tone fetch and
display, so it stays as-is until explicitly re-authorized. Same class:
the `a2-*` test fixtures whose metadata names amp captures.

Separately, user-facing STRINGS (tooltips/help blurbs) must not carry
third-party product names — the TapeEcho mode wave scrubbed its blurbs
accordingly (Pump describes "a classic compandor-style comp cell", never
the IC's product name). Pre-existing product-name blurbs in other effects'
UI strings are outside that wave's scope.

## State size & the slim gate

`test/src/state_size_tests.cpp` guards serialized state size; together
with the shipped-presets gate above it keeps persistence lean. Presets
are plain files named after the preset (README.md:26), so the store
(`plugin/include/PresetStore.h`) and host-state compatibility
(`plugin/src/ProcessorState.cpp`) are the two load-bearing files.
