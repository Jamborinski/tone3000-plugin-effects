---
type: "Reference"
title: "Presets & persistence"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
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
