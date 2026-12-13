---
type: "Reference"
title: "Presets & persistence"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-13T22:54:12.982Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-13T22:54:12.982Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-e6ddc64cd6088d75af275ee4
    resource: repo://plugin/src/effects/rackdelay/RackDelay.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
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

## Known state: embedded toneJson brand metadata (parked)

The factory presets' embedded `toneJson` model metadata still contains
brand strings (amp/gear names inside the tone-model data), and after the
factory-preset refreshes (76e7ffd0, 67dfd111) the shipped presets'
filenames/display names carry brand strings as well. This is a
**parked user decision** — scrubbing it risks breaking tone fetch and
display, so it stays as-is until explicitly re-authorized. Same class:
the `a2-*` test fixtures whose metadata names amp captures.

## State size & the slim gate

`test/src/state_size_tests.cpp` guards serialized state size; together
with the shipped-presets gate above it keeps persistence lean. Presets
are plain files named after the preset (README.md:26), so the store
(`plugin/include/PresetStore.h`) and host-state compatibility
(`plugin/src/ProcessorState.cpp`) are the two load-bearing files.
