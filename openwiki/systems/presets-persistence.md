---
type: "Reference"
title: "Presets & persistence"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-bd253121a6a1c6a2e64a23d4
    resource: repo://plugin/include/PresetStore.h
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-23775c3de52f3ab95a13cb8b
    resource: repo://README.md
  - id: openwiki-source-4a7a99331f3defbdecda67d2
    resource: repo://test/src/preset_tests.cpp
  - id: openwiki-source-95d19d59abc2626104f1ad90
    resource: repo://test/src/state_size_tests.cpp
---

# Presets & persistence

How TONE 3000 stores state, ships factory presets, and keeps old preset
files loadable after engine changes.

## Factory presets (neutral names, preserved ids)

The six shipped factory presets were renames during the de-branding
pass (**display + filename; internal ids preserved** so existing state
keeps resolving). Current names: **Bass Drive, Fullstack, Jazz Spread,
Blues Drive, Boutique Crunch, Pitch Shift** — the former vendor names are
not restated here (brand-free wiki law).

Gated by `FactoryPresetTest.ShippedPresetsAreSlimAndLoadOffline`
(`test/src/preset_tests.cpp`) — presets must stay slim and load fully
offline.

## The dual-key persistence fallback (the law)

When a param is renamed, old preset files must still load. The
established precedent (ProcessorState.cpp:1037-1041):

```cpp
getProperty("fetSag", getProperty("fetTimeWarp", 0.0))
```

**Write the new key; read new-then-old, same range.** The `lfoWave`
rename followed the same pattern. Any param rename must ship with its
dual-key read, not a silent break of user presets.

## Known state: embedded toneJson brand metadata (parked)

The factory presets' embedded `toneJson` model metadata still contains
brand strings (amp/gear names inside the tone-model data). This is a
**parked user decision** — scrubbing it risks breaking tone fetch and
display, so it stays as-is until explicitly re-authorized. Same class:
the `a2-*` test fixtures whose metadata names amp captures.

## State size & the slim gate

`test/src/state_size_tests.cpp` guards serialized state size; together
with the shipped-presets gate above it keeps persistence lean. Presets
are plain files named after the preset (README.md:25), so the store
(`plugin/include/PresetStore.h`) and host-state compatibility
(`plugin/src/ProcessorState.cpp`) are the two load-bearing files.
