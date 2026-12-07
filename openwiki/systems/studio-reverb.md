---
type: "Reference"
title: "Studio ReVerb"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-5fba7bd6fbd3028bb9aa2a86
    resource: repo://plugin/include/effects/reverb/plate/plate_engine.h
  - id: openwiki-source-d4b9a9adb1644505c083378b
    resource: repo://plugin/include/effects/reverb/Reverb.h
  - id: openwiki-source-a39b5bf3f0c2579fe0c85ecb
    resource: repo://plugin/include/effects/studioreverb/StudioReverb.h
  - id: openwiki-source-22db8812ec3771683e6a7ddc
    resource: repo://test/src/dat_probe_tests.cpp
---

# Studio ReVerb

`EffectKind::StudioReverb` — the 24-voice modelled reverb host with its
plate/DAT engines. Host: `plugin/include/effects/studioreverb/
StudioReverb.h`; engine: `plugin/include/effects/reverb/Reverb.h` +
`plugin/include/effects/reverb/plate/plate_engine.h`.

## Host + engine split

The host is split from the engine: **SREngineCore / EngineConfigTables /
ParamTables** plus `dsp/` and `legacy/` subtrees. **`Params` is a
13-parameter positional aggregate** mirrored in ChainBlock (the house
law — order is the save-compat contract).

**SRVERB2** is the repo's **own internal shorthand** ("Studio ReVerb 2",
SREngineCore.cpp) — kept everywhere; it is not a vendor token.

## Plate & DAT engines

The plate family runs the **Dattorro plate algorithm** (Dattorro 1997 —
academic citation kept per the de-branding rulings), modified and
restructured. **PLT/DAT**: `processDat` + `datApf` live in
`plate/plate_engine.h` behind the thin wrapper `plate/types/Reverb_DAT.h`;
DatGuards are pinned in `test/src/dat_probe_tests.cpp`. Plate wave
treatments carry the **"140 plate" family naming** (de-branded from the
former vendor name; the 140-plate pass kept measurement provenance).

## Fix-wave legacy-law re-derivation

The fix-wave tests re-derive legacy laws against **local reference
captures**: `PlateFamily` / `ReverbQuality` / `SpringCompare` load them
via `T3K_REPO_DIR` from `research/ir-refs/` — **gitignored local
material**, so the tests degrade gracefully when the material isn't
present. `PlateComb` **fingerprint pins at 1e-9**; `SpringCompare` is a
**gross-regression guard** (not a fingerprint).
