---
type: "Reference"
title: "Presets & persistence"
description: "How TONE 3000 stores state, ships factory presets, and keeps old preset files loadable: the dual-key rename fallback, the mode-wave save-contract params (rackDelay/tapeEcho/bbdChorus), the per-kind UI preset system (PresetStore), the ampTremolo and uniMod branches, the preset-bar reveal law, and the parked brand-metadata state."
tags: [presets, persistence, save-contract, nodeview, factory-presets]
openwiki_generated: true
generated: { by: "pi", at: "2026-12-15T17:34:08.628Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T17:34:08.628Z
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
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-23775c3de52f3ab95a13cb8b
    resource: repo://README.md
  - id: openwiki-source-10b822418c7692c2134a47f4
    resource: repo://resources/factory-presets/Dual%20Orange%20Merge.t3kpreset
  - id: openwiki-source-f1a3664be5a7f8171ca3069a
    resource: repo://test/src/amptremolo_tests.cpp
  - id: openwiki-source-09037f2fb6effc007cf36946
    resource: repo://test/src/factory_preset_tests.cpp
  - id: openwiki-source-95d19d59abc2626104f1ad90
    resource: repo://test/src/state_size_tests.cpp
  - id: openwiki-source-e64abcf08d0a00570997e629
    resource: repo://test/src/uni_mod_tests.cpp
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
established precedent (ProcessorState.cpp:1183; the write side is
:590):

```cpp
getProperty("fetSag", getProperty("fetTimeWarp", 0.0))
```

**Write the new key; read new-then-old, same range.** The `lfoWave`
rename followed the same pattern via its legacy/v2 store mapping
(`lfoWaveV2FromStore` / `lfoWaveLegacyFromStore`, ProcessorState.cpp:727-728
and :1202-1203). Any param rename must ship with its
dual-key read, not a silent break of user presets.

## Rack Delay mode axis + ping-pong (mode-wave params)

The Rack Delay mode wave appends two params to the save contract:
`rackDelayMode` (int 0..8 = `RackDelay::kNumModes`, append-only — values
are never renumbered; the display-only Crunch→Grit rename leaves index 8
and the `kCrunch` identifier untouched) and `rackDelayPingPong` (0/1).
Both default to 0 on every default-seeding surface and are clamped on
every load path:

- `plugin/include/ChainBlock.h:1472-1473` fields + `:1473` `rackDelayParams()`
  positional append; `:1507-1557` the wrapper-side smoothed per-mode trim
  gain (`rackDelayModeTrimGain` over `kRackDelayModeTrimDb` at `:1507`,
  `processRackDelayModeTrim` at `:1536`, mode index clamped) — per-mode level
  parity lives in the WRAPPER so engine renders stay digest-pinned.
- `plugin/src/ProcessorState.cpp:488-489` save; `:1101-1102` load with
  `juce::jlimit` clamps.
- `plugin/src/ProcessorChain.cpp:3633`/`:3661` both discrete-param lists,
  `:4581`/`:4607` setter branches (row default/copy/push alongside the other
  tapeEcho/rackDelay fields — copy `:2371-2372`/`:2466`, push
  `:2875-2876`/`:2970-2971`).
- `plugin/ui/model/ChainState.h` fields; `plugin/ui/model/ChainState.cpp:414-418` parse with clamp.

**Restore invariant:** per-mode entry fidelity seeds (vintage for
Standard/Tape/BBD/Grit, hi-fi for Smooth/Drift/Doubler/FET/Opto) fire only
on LIVE mode-change edges (`RackDelay.cpp:63-91`, the `lastMode_` latch).
The restore funnel `RackDelay::setParamsFromState` (`RackDelay.cpp:23-30`)
pre-syncs `lastMode_` before calling `setParams`, so loading a saved state
never fires an entry preset; the `ProcessorChain` `rackDelayMode` setter
mirrors the fidelity fields only on a live into-mode transition
(`ProcessorChain.cpp:4581` setter branch).

**PP status (2026-12-13):** the rack delay PP strip toggle was REMOVED from
the UI together with the `tapF_` slot infrastructure (commit `e88b6ab0`,
product call pending character tuning). `rackDelayPingPong` REMAINS a full
carrier — field, packer, save/load, whitelists, setter, parse, and preset
keys all unchanged (`NodeView.cpp:4904` factory seed) — settable via saved
states; the default stays 0 everywhere.

## TapeEcho mode axis + ping-pong (mode-wave params, 2026-12)

TapeEcho gained the same two-axis contract in one wave: `tapeEchoMode`
(int 0..8 = `TapeEcho::kNumModes`; Standard/Warped/Doubler/Dirty/Chrome/
Spliced/Pump/Clean/Warm; append-only — never renumbered) and
`tapeEchoPingPong` (0/1). The engine `TapeEcho::Params` positional order
ends `[..., width, detune, mode, pingPong]` (mode appended first, then PP;
the double→int packer entry uses the `static_cast<int>` idiom). Defaults
are triple-consistent (0 everywhere) and every load path clamps with
`jlimit`:

- `plugin/include/ChainBlock.h:1079-1080` fields; `:1081-1095`
  `tapeEchoParams()` positional append + ORDER comment; `:1564`
  `kTapeEchoModeTrimDb` (surgical law: every entry exactly 0 or ≤ −3 dB;
  the shipped table trims only Chrome at −4.0 dB) + `kTapeEchoTrimTauSec
  = 0.05`; `:1594` the smoothed `tapeEchoModeTrimGain` /
  `processTapeEchoModeTrim` (mode index clamped).
- `plugin/src/ProcessorState.cpp:374,377` save; `:950,953` load with
  jlimit clamps; `:1345` engine push via `setParamsFromState` (see the
  restore invariant below).
- `plugin/src/ProcessorChain.cpp:1955-1956` row defaults, `:2371-2372`
  copy, `:2875-2876` property push, `:3633`/`:3661` both whitelist lists
  (mode + PP are one-shot discrete picks), `:4219` the mode setter
  (clamp → `intoMode` edge → entry-seed mirror onto the block fields),
  `:4265` the PP setter (plain `(value >= 0.5) ? 1 : 0` — PP has no
  latch and no seed interaction).
- `plugin/ui/model/ChainState.h:258-259` ChainItem fields;
  `plugin/ui/model/ChainState.cpp:277-283` parse with clamp.

**Restore invariant (TapeEcho):** per-mode entry seeds fire only on LIVE
mode-change edges — `TapeEcho.cpp:219` checks `modeChanged` against the
`lastMode_` latch, applies `applyEntrySeed` (`TapeEcho.h:148`), and updates
the latch AFTER the check (`TapeEcho.cpp:239`). The restore funnel
`TapeEcho::setParamsFromState` (`TapeEcho.cpp:422-426`, declared
`TapeEcho.h:210-215`) pre-syncs `lastMode_` before calling `setParams`, so
loading a saved state (or a DAW program change) never fires an entry seed,
and same-mode reselect never refires. Before this wave TapeEcho had no
latch and the ProcessorState push used plain `setParams`.

**Wrapper-side parity:** the per-mode trim gain is applied post-engine /
pre-mix in `plugin/src/Processor.cpp:1923`, with snap-on-prepare at
`:803-805` (a created/restored block starts at its own mode's level). The
engine renders stay digest-pinned — Standard's golden digest `0x528B23C4`
(test/src/tape_echo_tests.cpp) must not move under any mode/PP work, and
PP-off is bit-identical to the pre-PP engine (pinned by
`TapeEchoPingPongTest.OffIsGoldenDigest`).

**PP status (2026-12-13):** the tape echo PP strip toggle was REMOVED from
the UI (commit `e88b6ab0`, product call pending character tuning — the tape
strip is back to H1/H2/H3/Rev/Sync). `tapeEchoPingPong` REMAINS a full
carrier — field, packer, save/load, whitelists, setter, parse, preset keys
and factory seeds (`NodeView.cpp:5226`) all unchanged — settable via saved
states; the default stays 0 everywhere. The engine law and all PP tests stay
intact underneath for the re-enable decision.

## Per-kind UI presets — the tapeEcho branch

A second, independent preset layer sits under the chain-level `.t3kpreset`
system: the per-effect-kind UI preset system (`t3k::presets` —
`plugin/include/PresetStore.h:13-31` data shape, `plugin/src/PresetStore.cpp:7-58`
JSON persistence, one file per kind at `<appdata>/<kind>Presets.json`, no
versioning/schema). TapeEcho joined it in the mode wave:

- **Factory table** (`presetFactoryTable`, `plugin/ui/views/nodeview/NodeView.cpp:4782`):
  the tapeEcho branch (`:5178`) ships two presets — **Fresh** (clean new
  tape: age 0, noise 0, hum 0, wow 0.15, treble 0.6) and **Vintage** (worn
  transport: age 2, noise 0.5, hum 1, wow 0.5, treble 0.35) — each carrying
  ALL tape params with `tapeEchoMode` FIRST (the mode key leads because the
  ProcessorChain mode setter can re-seed on a live transition — the
  ocean/spring precedent) and `tapeEchoPingPong` LAST (`:5226`; PP has no
  latch, so its order is free).
- **Capture** (`presetCapture`, `NodeView.cpp:4549`): the tapeEcho branch
  (`:4724`) captures the same key order — mode FIRST (rackReverbVint-first
  rule: every field is captured AFTER the latch key so recall overwrites
  any re-seed), PP last (`:4762`).
- **Visibility:** `refreshModeLine` hides the four preset buttons by
  default and the shared reveal branch never sees tapeEcho (it has its own
  earlier branch), so the tapeEcho branch reveals
  presetB/presetNameB/savePresetB/deletePresetB itself (`:2190-2202`,
  `updatePresetButtons()` at `:2201`). Note `openPresetMenu` early-returns when the
  factory table is empty — a kind needs at least one factory preset for the
  bar to function at all.
- **User persistence:** saved user presets land in `tapeEchoPresets.json`
  automatically. Per-kind presets carry NO save-contract obligations —
  they are free-form name→double maps applied through `setBlockParam`, and
  missing keys on old files are simply never applied. The contract-bearing
  values for this effect are the `tapeEchoMode`/`tapeEchoPingPong` ints
  above, not the preset files.

## Per-kind UI presets — the ampTremolo branch (2026-12-15)

Amp Tremolo joined the per-kind preset layer with the full wave
(BBD-Chorus pattern):

- **Factory table** (`presetFactoryTable`, `NodeView.cpp:4835`): the
  ampTremolo branch (`:5063`) ships five rows — `kAmpTremPresets`
  (`:5077-5083`): **Factory** (0 Optical / 4.0 Hz / 0.50 / 0 dB — the
  engine-default reference law), **Slow Chop** (0 / 1.5 / 0.70 / 0),
  **Bias Grind** (1 / 5.0 / 0.85 / +3), **Harmonic Pulse** (2 / 8.0 /
  0.60 / 0), **Clean Trem** (0 / 4.0 / 0.30 / −6). Every row carries ALL
  4 params with `ampTremoloStyle` FIRST (the zero-seed law — never rely on
  defaults), values in REAL units (Hz / dB) inside the engine clamps, and
  product-language SHORT names (the ocean rule — the 156px menu column
  ellipsizes).
- **Capture** (`presetCapture`, `NodeView.cpp:4581`; keys `:4680-4683`):
  the same 4 keys in the same order — style first; mix/In/Out are NEVER
  captured (they are block-level, not effect params).
- **Visibility:** ampTremolo rides the SECOND chain's reveal list
  (`:2588-2590`) — see the reveal law below.
- **User persistence:** saved user presets land in
  `ampTremoloPresets.json` automatically (`t3k::presets::Store`).
- **Law test:** `FactoryPresetSeedsApplyAndRender`
  (`test/src/amptremolo_tests.cpp:379`) duplicates the table rows
  verbatim, applies them through the real `setBlockParam` path, and asserts
  finite+audible renders with pairwise distinctness (0.10 nrmsd) — so a
  factory-table edit that drifts from the test fails the suite.

## Per-kind UI presets — the uniMod branch (2026-12-15)

UniMod joined the per-kind preset layer with its mode wave (the June
pattern, mode key first):

- **Factory table** (`presetFactoryTable`, `NodeView.cpp:4835`): the uniMod
  branch (`:5185`) ships five rows — `kUniModPresets` (`:5203-5209`):
  **Factory** (mode 0 at engine defaults — the bit-identical reference
  law), **Swirl** (mode 2: swirl 0.60 over the mode's 0.45 bias floor,
  feedback 0.15 for body), **Ensemble** (mode 3: spread 0.70 / width 0.75
  so the static decorrelation reads wide; the engine's 0.85/0.70 floors do
  the heavy lifting), **Throb** (mode 5: feedback 0.30 so the pump has
  signal to breathe), **Grit** (mode 6: feedback 0.70 — the mode's 0.35
  floor is the minimum, the dial is the grit amount). Every row carries
  ALL 12 uniMod params with `uniModMode` FIRST (the zero-seed law — the
  juneChorus rule); Deep/Dark ship no dedicated row (the character dials'
  universality covers them).
- **Capture** (`presetCapture`, `NodeView.cpp:4581`; uniMod keys
  `:4715-4726`): the same 12 keys in the same order — mode first,
  SpeedDiv2/Big last.
- **Visibility:** uniMod rides the SECOND chain's reveal list
  (`:2588-2590`) — see the reveal law below. The mode selection itself
  moved to the family menu (the Chor/Vib toggle pair is gone); the header
  slot keeps only /2 + Fat (`:3390-3391`).
- **User persistence:** saved user presets land in `uniModPresets.json`
  automatically (`t3k::presets::Store`); `openPresetMenu` (`:5516`) no
  longer early-returns for uniMod because the factory table is non-empty.
- **Law tests:** the `UniModModeWave` suite (`test/src/uni_mod_tests.cpp`)
  duplicates the factory rows verbatim, applies them through the real
  `setBlockParam` path at 100% wet mix (the audition regime — at the
  default 50% mix the chain nrmsd collapses to 0.016-0.041), and asserts
  finite+audible renders with pairwise distinctness (measured 0.21-0.50 vs
  the 0.10 gate), plus a capture→store→load state round-trip.

## The preset-bar reveal law + sibling repairs (2026-12-15)

`refreshModeLine` (`NodeView.cpp:1822`) runs TWO if-chains over the kind:
the first holds the per-kind mode-line/knob branches, the second holds the
reverb-family-style list that reveals the preset bar
(`:2588-2590` — retroreverb, studioreverb, rackreverb, studioChorus,
springReverb, oceanReverb, ampTremolo, **uniMod**). The four preset buttons are
hidden by default (no-leak rule) and only a reveal branch shows them.

**The squash law (the bug class this closes):** a kind-branch reveal placed
in the FIRST chain was historically squashed by the final `else` of the
second chain, which re-hid `presetB` for every kind not on its list. The
fix (ampTremolo wave): the final `else` no longer hides the bar, and new
kinds either join the second-chain list or get their own reveal branch (as
tapeEcho does at `:2190-2202`). Five UiTestbed pins prove the repaired
state (`plugin/ui/testbed/SelfTests.cpp:5823,5884,5930,5973,6026` —
ampTremolo + the four siblings, each proven to FAIL pre-fix).

**Sibling repairs shipped in the same wave:** the juneChorus
(`:1991-1999`), bbdChorus (`:2033-2041`), and bbdDelay (`:2327-2335`)
preset bars were restored with their `layoutStripKnobs` shifts (rackReverb
and juneChorus +2×44+6, uniMod +2×44+6 for /2+Fat, bbdChorus +44+6,
bbdDelay +3×44+6, `:3386-3395`); tapeEcho keeps its PP toggle REMOVED
(product call `e88b6ab0`) but its five routing toggles wrapped to header
row 2 (y=45, 44×18 cells, `:3422` + `:3563-3571`) per the user's product
decision. The uniMod mode wave moved its mode selection into the family
menu and kept /2 + Fat in the header slot (`:3390-3391`, `:3435`). Verification standard:
real-app `UiTestbed --capture` — TileShot strip PNGs do NOT paint preset
buttons for ANY kind, so they are not evidence.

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
