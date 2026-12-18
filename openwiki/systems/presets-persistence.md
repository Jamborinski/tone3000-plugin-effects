---
type: "Reference"
title: "Presets & persistence"
description: "How TONE 3000 stores state, ships factory presets, and keeps old preset files loadable: the dual-key rename fallback, the mode-wave save-contract params (rackDelay/tapeEcho/bbdChorus), the per-kind UI preset system (PresetStore), the ampTremolo, uniMod, vibrato, phaser, autowah, c1Chorus and fetCompressor branches, THE DEFAULT-ROW LAW (2026-12-15: every selector kind's first 'Default' row == exact fresh-insert NSDMI), the preset-bar reveal law, and the parked brand-metadata state."
tags: [presets, persistence, save-contract, nodeview, factory-presets]
openwiki_generated: true
generated: { by: "unknown", at: "2026-12-18T19:13:48.701Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T19:13:48.701Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
  - id: openwiki-source-bd253121a6a1c6a2e64a23d4
    resource: repo://plugin/include/PresetStore.h
  - id: openwiki-source-a85441fdc4db6201f83d500c
    resource: repo://plugin/src/effects/fetcompressor/FetCompressor.cpp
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
  - id: openwiki-source-44f6dfbbe93c22f4f01d2fc3
    resource: repo://plugin/ui/model/ChainState.h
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
  - id: openwiki-source-21f3e62c2571beacc2a9b026
    resource: repo://test/src/c1_chorus_tests.cpp
  - id: openwiki-source-34942db957942a87aa1908e9
    resource: repo://test/src/chain_load_param_restore_tests.cpp
  - id: openwiki-source-34a79a04e9ddbb2ab43b3d18
    resource: repo://test/src/effect_ui_scale_tests.cpp
  - id: openwiki-source-09037f2fb6effc007cf36946
    resource: repo://test/src/factory_preset_tests.cpp
  - id: openwiki-source-8e394cf3f5a70c9ed48b76f9
    resource: repo://test/src/fet_compressor_effect_tests.cpp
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
established precedent (ProcessorState.cpp:1201; the write side is
:598):

```cpp
getProperty("fetSag", getProperty("fetTimeWarp", 0.0))
```

**Write the new key; read new-then-old, same range.** The `lfoWave`
rename followed the same pattern via its legacy/v2 store mapping
(`lfoWaveV2FromStore` / `lfoWaveLegacyFromStore`, ProcessorState.cpp:735-736
and :1220-1221). Any param rename must ship with its dual-key read, not a
silent break of user presets.

## Rack Delay mode axis + ping-pong (mode-wave params)

The Rack Delay mode wave appends two params to the save contract:
`rackDelayMode` (int 0..8 = `RackDelay::kNumModes`, append-only — values
are never renumbered; the display-only Crunch→Grit rename leaves index 8
and the `kCrunch` identifier untouched) and `rackDelayPingPong` (0/1).
Both default to 0 on every default-seeding surface and are clamped on
every load path:

- `plugin/include/ChainBlock.h:1494-1495` fields + `rackDelayParams()`
  positional append; `:1529` `kRackDelayModeTrimDb` + the wrapper-side
  smoothed per-mode trim gain (`:1562`, mode index clamped) — per-mode
  level parity lives in the WRAPPER so engine renders stay digest-pinned.
- `plugin/src/ProcessorState.cpp:497`/`:496` save (mode/PP); `:1119`/`:1120`
  load with `juce::jlimit` clamps.
- `plugin/src/ProcessorChain.cpp` both discrete-param lists (mode is a
  one-shot discrete pick, `isEffectParam` ~`:3663-3694` +
  `isDiscreteEffect` `:3695`), row default `:2063-2064`, copy
  `:2488-2489`, property push `:3000-3001`, setter branches (mode setter
  with the `intoMode` edge at `:4652-4653`, PP setter alongside).
- `plugin/ui/model/ChainState.h` fields; `plugin/ui/model/ChainState.cpp:424-426`
  parse with clamp.

**Restore invariant:** per-mode entry fidelity seeds (vintage for
Standard/Tape/BBD/Grit, hi-fi for Smooth/Drift/Doubler/FET/Opto) fire only
on LIVE mode-change edges (`RackDelay.cpp:63-91`, the `lastMode_` latch).
The restore funnel `RackDelay::setParamsFromState` (`RackDelay.cpp:23-30`)
pre-syncs `lastMode_` before calling `setParams`, so loading a saved state
never fires an entry preset; the `ProcessorChain` `rackDelayMode` setter
mirrors the fidelity fields only on a live into-mode transition
(`ProcessorChain.cpp` mode setter branch, `intoMode` at `:4652`).

**PP status (2026-12-13):** the rack delay PP strip toggle was REMOVED from
the UI together with the `tapF_` slot infrastructure (commit `e88b6ab0`,
product call pending character tuning). `rackDelayPingPong` REMAINS a full
carrier — field, packer, save/load, whitelists, setter, parse, and preset
keys all unchanged (`NodeView.cpp:5410`-area factory seed) — settable via
saved states; the default stays 0 everywhere.

## TapeEcho mode axis + ping-pong (mode-wave params, 2026-12)

TapeEcho gained the same two-axis contract in one wave: `tapeEchoMode`
(int 0..8 = `TapeEcho::kNumModes`; Standard/Warped/Doubler/Dirty/Chrome/
Spliced/Pump/Clean/Warm; append-only — never renumbered) and
`tapeEchoPingPong` (0/1). The engine `TapeEcho::Params` positional order
ends `[..., width, detune, mode, pingPong]` (mode appended first, then PP;
the double→int packer entry uses the `static_cast<int>` idiom,
`ChainBlock.h:1083-1097`). Defaults are triple-consistent (0 everywhere)
and every load path clamps with `jlimit`:

- `plugin/include/ChainBlock.h:1081-1082` fields; `:1083-1097`
  `tapeEchoParams()` positional append + ORDER comment; `:1586`
  `kTapeEchoModeTrimDb` (surgical law: every entry exactly 0 or ≤ −3 dB;
  the shipped table trims only Chrome at −4.0 dB) + the trim-tau constant;
  `:1620` the smoothed `tapeEchoModeTrimGain` (mode index clamped).
- `plugin/src/ProcessorState.cpp:374`/`:377` save (mode/PP); `:958`/`:961`
  load with jlimit clamps; `:1363` engine push via `setParamsFromState`
  (see the restore invariant below).
- `plugin/src/ProcessorChain.cpp:1960-1961` row defaults, `:2385-2386`
  copy, `:2897-2898` property push, both whitelist lists (`isEffectParam`
  ~`:3663-3694`, `isDiscreteEffect` `:3695` — mode + PP are one-shot
  discrete picks), `:4253` the mode setter (clamp → `intoMode` edge at
  `:4262-4263` → entry-seed mirror onto the block fields), `:4299-4303`
  the PP setter (plain `(value >= 0.5) ? 1 : 0` — PP has no latch and no
  seed interaction).
- `plugin/ui/model/ChainState.h:261-262` ChainItem fields;
  `plugin/ui/model/ChainState.cpp:278-283` parse with clamp.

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
pre-mix in `plugin/src/Processor.cpp:1923-1924`
(`processTapeEchoModeTrim`), with snap-on-prepare so a created/restored
block starts at its own mode's level (`:795-805` comment area). The
engine renders stay digest-pinned — Standard's golden digest `0x528B23C4`
(test/src/tape_echo_tests.cpp) must not move under any mode/PP work, and
PP-off is bit-identical to the pre-PP engine (pinned by
`TapeEchoPingPongTest.OffIsGoldenDigest`).

**PP status (2026-12-13):** the tape echo PP strip toggle was REMOVED from
the UI (commit `e88b6ab0`, product call pending character tuning — the tape
strip is back to H1/H2/H3/Rev/Sync). `tapeEchoPingPong` REMAINS a full
carrier — field, packer, save/load, whitelists, setter, parse, preset keys
and factory seeds (`NodeView.cpp:5410`) all unchanged — settable via saved
states; the default stays 0 everywhere. The engine law and all PP tests
stay intact underneath for the re-enable decision.

## The Default-row law (2026-12-15, user-ruled)

**Every kind with a preset selector carries a FIRST factory row named
"Default" whose values byte-exactly equal the fresh-insert ChainBlock
NSDMI** — one click returns the block to its exact fresh state. Applying
presets never writes to the store (only save/rename/delete do); the row is
a pure launcher entry like any other. Verified inventory: **18 selector-
carrying kinds, all default-row-backed, one naming exception** —
rackreverb, studioreverb, rackDelay, oceanReverb, springReverb, ampTremolo,
bbdDelay, juneChorus, uniMod, vibrato, phaser, bbdChorus, tapeEcho,
retroreverb, studioChorus, autowah, c1Chorus, fetCompressor (c1Chorus
joined 2026-12-17 with the kind itself; fetCompressor joined 2026-12-18
with its six ENGINE-named rows — the first row is "Studio", not
"Default", because the rows are built from `FetCompressor::presetName`
(the engine is the single source) and Studio IS the fresh-insert NSDMI,
byte-exact, pinned by `FetCompressorTest.PresetReseedContract`; the autowah Default row carries the post-ruling
fresh-insert face: autowahMode = 2 Quack, the 2026-12-15 audition ruling —
the row stayed byte-exact to the NSDMI when the default moved).

**The renames** (values unchanged unless noted; NSDMI re-verified per kind):
"Factory" → "Default" for rackDelay, ampTremolo, bbdDelay, juneChorus,
uniMod, bbdChorus; studioChorus "Standard" → "Default" (the de-facto
default row — the mode-0 row that already equalled NSDMI); tapeEcho
"Fresh" → "Default" WITH a value re-cut — the one kind whose default-named
row diverged from NSDMI (wow 0.15→0.25, treble 0.6→0.5; measured
Default-vs-Vintage pairwise 1.55224, no retune needed).

**Rows added by the wave**: vibrato, phaser (Default + six characters,
round-trips assert 7 rows), autowah (Default + five characters, round-trip
asserts 6 rows; every row carries all 8 kind params with autowahMode FIRST
+ autowahDirection SECOND), oceanReverb (Default 11 keys + six curated),
springReverb (Default 12 keys + five), rackReverb (Default 18 keys + five
curated), studioreverb (a single Default row, 13 keys, built with the same
`srverbVoice0Mod*01()` forwarders the NSDMI seeds from — this REPAIRED the
dead no-op Presets button: `openPresetMenu` early-returns on an empty
factory table, so studioreverb's saved user presets were previously
unloadable from the UI).

**Reachability repairs**: rackDelay already had an exact-match row but the
bar was never revealed and no capture branch existed (Save captured
nothing) — it joined the second-chain reveal list and gained a 23-key
capture branch with `rackDelayMode` + `rackDelayVint` leading (the mode
setter mirrors vint on live transitions, `RackDelay::kModeEntersVintage`;
noise is NOT in the vint re-seed set).

**The rackReverb vint ruling (the determinism fix)**: the Default row
carries `rackReverbVint = 0.0` (the fresh-insert hi-fi value); all five
curated rows gained `rackReverbVint = 1.0` — their explicit fidelity set
IS the vint re-seed set. Previously ALL rows OMITTED the vint key, so
applying a factory row left vint at whatever the block happened to hold —
latent nondeterminism, now fixed. **General law: every factory/apply key
set must include the latch/re-seed keys**, never rely on block state.

**Test conventions**: the row table is a file-static in NodeView.cpp (UI
code excluded from DspTests), so each suite holds a PRIVATE VERBATIM COPY
kept in sync by convention comments — the Default row must equal the
packer defaults in-test (e.g. `amptremolo_tests.cpp:377` "Default row must
equal the engine defaults at style 0"), and kinds whose Default row
arrived via the law wave EXCLUDE index 0 from the pairwise character
matrix with an in-test rationale (a defaults row is legitimately close to
gentle character rows). Known gaps (recorded, not created — scope
decision): no factory-table tests exist for rackreverb or studioreverb.

## Per-kind UI presets — the tapeEcho branch

A second, independent preset layer sits under the chain-level `.t3kpreset`
system: the per-effect-kind UI preset system (`t3k::presets` —
`plugin/include/PresetStore.h:13-31` data shape, `plugin/src/PresetStore.cpp:7-58`
JSON persistence, one file per kind at `<appdata>/<kind>Presets.json`, no
versioning/schema). TapeEcho joined it in the mode wave:

- **Factory table** (`presetFactoryTable`, NodeView.cpp — anchors move
  with kind additions, locate by symbol): the tapeEcho branch ships two
  presets — **Default** (clean new tape: age 0, noise 0, hum 0, wow 0.25,
  treble 0.5 — renamed from "Fresh" in the 2026-12-15 Default-row wave;
  the ONLY kind whose default-named row diverged from NSDMI, so the values
  were re-cut to the fresh-insert law: wow 0.15→0.25, treble 0.6→0.5;
  measured Default-vs-Vintage 1.55224) and **Vintage** (worn transport:
  age 2, noise 0.5, hum 1, wow 0.5, treble 0.35) — each carrying
  ALL tape params with `tapeEchoMode` FIRST (the mode key leads because the
  ProcessorChain mode setter can re-seed on a live transition — the
  ocean/spring precedent) and `tapeEchoPingPong` LAST (PP has no latch, so
  its order is free).
- **Capture** (`presetCapture`, `NodeView.cpp:4609`): the tapeEcho branch
  (`:4821`) captures the same key order — mode FIRST (rackReverbVint-first
  rule: every field is captured AFTER the latch key so recall overwrites
  any re-seed), PP last (`:4859`).
- **Visibility:** `refreshModeLine` hides the four preset buttons by
  default and the shared reveal branch never sees tapeEcho (it has its own
  earlier branch), so the tapeEcho branch reveals
  presetB/presetNameB/savePresetB/deletePresetB itself (`:2160` branch,
  `updatePresetButtons()` at `:2225`). Note `openPresetMenu` early-returns
  when the factory table is empty — a kind needs at least one factory
  preset for the bar to function at all.
- **User persistence:** saved user presets land in `tapeEchoPresets.json`
  automatically. Per-kind presets carry NO save-contract obligations —
  they are free-form name→double maps applied through `setBlockParam`, and
  missing keys on old files are simply never applied. The contract-bearing
  values for this effect are the `tapeEchoMode`/`tapeEchoPingPong` ints
  above, not the preset files.

## Per-kind UI presets — the ampTremolo branch (2026-12-15)

Amp Tremolo joined the per-kind preset layer with the full wave
(BBD-Chorus pattern):

- **Factory table** (`presetFactoryTable` — anchors move with kind
  additions, locate by symbol): the ampTremolo branch ships five rows —
  `kAmpTremPresets` (branch ~`:5316`, rows `:5330-5334`): **Default**
  (0 Optical / 4.0 Hz / 0.50 / 0 dB — the engine-default reference law;
  renamed from "Factory" in the 2026-12-15 law wave, values unchanged),
  **Slow Chop** (0 / 1.5 / 0.70 / 0), **Bias Grind** (1 / 5.0 / 0.85 / +3),
  **Harmonic Pulse** (2 / 8.0 / 0.60 / 0), **Clean Trem** (0 / 4.0 / 0.30 /
  −6). Every row carries ALL
  4 params with `ampTremoloStyle` FIRST (the zero-seed law — never rely on
  defaults), values in REAL units (Hz / dB) inside the engine clamps, and
  product-language SHORT names (the ocean rule — the 156px menu column
  ellipsizes).
- **Capture** (`presetCapture`, `NodeView.cpp:4609`; keys `:4701-4712`):
  the same 4 keys in the same order — style first; mix/In/Out are NEVER
  captured (they are block-level, not effect params).
- **Visibility:** ampTremolo rides the SECOND chain's reveal list
  (`:2610-2613`) — see the reveal law below.
- **User persistence:** saved user presets land in
  `ampTremoloPresets.json` automatically (`t3k::presets::Store`).
- **Law test:** `FactoryPresetSeedsApplyAndRender`
  (`test/src/amptremolo_tests.cpp:379`; the in-test assertion at `:377`
  reads "Default row must equal the engine defaults at style 0") duplicates
  the table rows verbatim, applies them through the real `setBlockParam`
  path, and asserts finite+audible renders with pairwise distinctness
  (0.10 nrmsd) — so a factory-table edit that drifts from the test fails
  the suite.

## Per-kind UI presets — the uniMod branch (2026-12-15)

UniMod joined the per-kind preset layer with its mode wave (the June
pattern, mode key first):

- **Factory table** (`presetFactoryTable` — anchors move with kind
  additions, locate by symbol): the uniMod branch ships five rows —
  `kUniModPresets`: **Default** (mode 0 at engine defaults — the
  bit-identical reference law; renamed from "Factory" in the 2026-12-15
  law wave, values unchanged), **Swirl** (mode 2: swirl 0.60 over the
  mode's 0.45 bias floor, feedback 0.15 for body), **Ensemble** (mode 3:
  spread 0.70 / width 0.75 so the static decorrelation reads wide; the
  engine's 0.85/0.70 floors do the heavy lifting), **Throb** (mode 5:
  feedback 0.30 so the pump has signal to breathe), **Grit** (mode 6:
  feedback 0.70 — the mode's 0.35 floor is the minimum, the dial is the
  grit amount). Every row carries ALL 12 uniMod params with `uniModMode`
  FIRST (the zero-seed law — the juneChorus rule); Deep/Dark ship no
  dedicated row (the character dials' universality covers them).
- **Capture** (`presetCapture`, `NodeView.cpp:4609`; uniMod keys
  `:4751-4772`): the same 12 keys in the same order — mode first,
  SpeedDiv2/Big last.
- **Visibility:** uniMod rides the SECOND chain's reveal list
  (`:2610-2613`) — see the reveal law below. The mode selection itself
  moved to the family menu (the Chor/Vib toggle pair is gone); the header
  slot keeps only /2 + Fat (`:3455-3470` header-slot block).
- **User persistence:** saved user presets land in `uniModPresets.json`
  automatically (`t3k::presets::Store`); `openPresetMenu` (`:5600`) no
  longer early-returns for uniMod because the factory table is non-empty.
- **Law tests:** the `UniModModeWave` suite (`test/src/uni_mod_tests.cpp` —
  `FactoryPresetRowsRender` at `:2406`, `PresetRowsSurviveStateRoundTrip`
  at `:2496`) duplicates the factory rows verbatim, applies them through
  the real `setBlockParam` path at 100% wet mix (the audition regime — at
  the default 50% mix the chain nrmsd collapses to 0.016-0.041), and
  asserts finite+audible renders with pairwise distinctness (measured
  0.21-0.50 vs the 0.10 gate), plus a capture→store→load state
  round-trip.

## Per-kind UI presets — the vibrato branch (2026-12-15)

Vibrato joined the per-kind preset layer the same wave it joined the enum
(June pattern, mode key first):

- **Factory table** (`presetFactoryTable` — anchors move with kind
  additions, locate by symbol): the vibrato branch ships SEVEN rows —
  led by **Default** (2026-12-15 law wave: rate 0.5 / depth 0.5 / time
  0.4 / spread 0 / tone 0.5 / fb 0 / mode 0 == NSDMI exact; the law test's
  pairwise matrix excludes index 0) — then `kVibratoPresets`: **Shimmer**
  (mode 0: slow subtle guitar shimmer), **Classic** (mode 0: ~6 Hz
  analog-style pedal vibrato), **Tape Wobble** (mode 1: slow + dark +
  drifty warped-tape character), **Spin** (mode 2: fast clean spin),
  **Wide Drift** (mode 2: spread 0.90, near-inverted L/R), **Random
  Warble** (mode 3: glitchy sample-and-hold). Every row carries ALL 7
  vibrato params with `vibratoMode` FIRST (the zero-seed law — the
  juneChorus/uniMod rule); brand-free short names (Law 9 — the 156px menu
  column ellipsizes).
- **Capture** (`presetCapture`, `NodeView.cpp:4609`; vibrato keys
  `:4735-4751`): the same 7 keys in the same order — mode first; mix/In/Out
  are NEVER captured (block-level).
- **Visibility:** vibrato rides the SECOND chain's reveal list (`:2612-2613
  — k == "uniMod" || k == "vibrato"`) — see the reveal law below. The mode
  line carries the active mode name; selection is the family menu
  (`modeTable`'s vibrato entry, blurb table `:362`); there are NO header-slot
  toggles in v1, so no clearance assertions.
- **User persistence:** saved user presets land in `vibratoPresets.json`
  automatically (`t3k::presets::Store`); `openPresetMenu` (`:5600`) works
  because the factory table is non-empty.
- **Law tests:** the preset suites in `test/src/vibrato_tests.cpp`
  duplicate the factory rows verbatim, apply them through the real
  `setBlockParam` path at 100% wet mix (the audition regime), assert
  finite+audible renders with pairwise distinctness (measured ≥ 1.15 nrmsd
  vs the 0.10 gate), plus a capture→store→load `PresetStore` round-trip.

## Per-kind UI presets — the autowah branch (2026-12-15)

AutoWah joins the per-kind preset layer with the kind itself (the wave's
closeout): `presetCapture` captures all 8 kind params with `autowahMode`
FIRST + `autowahDirection` SECOND (the positional-packer order); the factory
table ships six rows (Default + Funk Swell/Talker/Deep Dive/Static Quack/
Cathedral Bloom — the Default row == the fresh-insert NSDMI with the Quack
default, see the Default-row law above); the preset-bar reveal rides the
second chain's list. The strip's header also carries the Up|Down direction
`CycleToggle` (the StudioComp latency recipe), which joins the
`layoutStripKnobs` preset-bar SHIFT list — the bar moves right by the
cycle's `preferredWidth() + 6` (the one content-sized entry) so the cycle
sits between the mode button and Presets (the autowah6 overlap fix, pinned
by bounding-box intersection expects). User presets land in
`autowahPresets.json` via `t3k::presets::Store`. Law tests:
`test/src/autowah_tests.cpp` `FactoryPresetsApplyAndRender` /
`PresetStoreRoundTrip` duplicate the rows verbatim (private copies, the
file-static-table convention) and apply through real `setBlockParam` at
100% wet; UiTestbed pins `AutoWahStripShowsPresetBar` + the direction-cycle
selftest. Engine/system detail: [autowah](autowah.md).

## Per-kind UI presets — the c1Chorus branch (2026-12-17)

C-1 Chorus joins the per-kind preset layer with the kind itself (the
bbdChorus pattern) and carries its own save-contract wave:

- **Carrier rows:** six `c1Chorus*` ChainItem fields — Level/Intensity/
  VibDepth/VibRate default 0.5, StereoSpread default 1.0 (a CONTINUOUS
  clamped 0..1 fraction on parse — the 0/1 detent quantization was removed
  with the continuous-knob wave, `61429bf0`), Mode default 0 — at
  `plugin/ui/model/ChainState.h:385-390`; the
  block Mix rides the standard `params.mix` rail, NOT a c1 key (the
  bbdChorus pattern — the engine has no mix param). The save contract runs
  all five carriers: ChainBlock fields + the positional `c1ChorusParams()`
  packer (`ChainBlock.h:1500-1530`, mode appended LAST matching
  `C1Chorus::Params`) → ProcessorState save (`ProcessorState.cpp:490-495`)
  / load with jlimit clamps + factory fallbacks (`:1121-1127`, mode
  clamped to `kNumModes-1`) → ProcessorChain rows (`:2078-2084`,
  `:2530-2535`, `:3064-3069`) → ChainItem parse. **Backward compat:** old
  files missing any c1 key take the factory-default fallbacks in
  `parseItem` (`ChainState.cpp:404-413`) and the ProcessorState load
  defaults — a pre-C-1 project loads with the exact fresh-insert face.
  Insert re-arm rides the LEVEL carrier (`ProcessorChain.cpp:542-548` —
  there is no `c1ChorusMix` param to re-arm).
- **Factory table** (`presetFactoryTable` — anchors move with kind
  additions, locate by symbol; branch at `NodeView.cpp:6121`): four rows —
  `kC1ChorusPresets` (`:6137-6142`): **Default** (the byte-exact
  fresh-insert NSDMI: level 0.5, mode 0, intensity 0.5, vibDepth 0.5,
  vibRate 0.5, stereoSpread 1), **Classic** (the subtle ensemble: intensity
  0.25, vibDepth 0.3, vibRate 0.4, spread ON), **Ensemble** (the wide wash:
  intensity 0.85, vibDepth 0.6, vibRate 0.55, spread OFF), **Spin** (the
  2026-12 eight-mode wave's quadrature vibrato, mode 5 — vibrato-family
  row, the dry is muted so the audition is the pure modulated wet) — every row
carries ALL params incl. the block mix (0.5) with `c1ChorusMode` FIRST
  (the bbdChorus rule); no mode ever moves a knob, so the captured dials
  ARE what runs.
- **Capture** (`presetCapture`, `NodeView.cpp:5014`; c1 keys `:5233-5246`):
  the same 6 kind params in the `c1ChorusParams()` packer order — mode
  first; mix/In/Out are NEVER captured (block-level).
- **Visibility:** c1Chorus carries its OWN reveal branch in the FIRST chain
  (the bbdChorus pattern — the shared second-chain list never sees it):
  the branch reveals the four preset buttons itself (`NodeView.cpp:2151-2195`).
  There is NO GR-bar/`peak`-payload repoint — the peak meter was removed
  (`0b514c17`) — and NO header-slot clearance concern: the Spread toggle was
  replaced by the 8th strip knob (`61429bf0`), so the preset bar's
  `layoutStripKnobs` path carries no toggle to sit clear of (pinned by the
  rewritten testbed assertion).
- **User persistence:** saved user presets land in `c1ChorusPresets.json`
  automatically (`t3k::presets::Store`); per-kind presets carry NO
  save-contract obligations (missing keys are simply never applied).
- **Law tests:** `test/src/c1_chorus_tests.cpp` duplicates the rows
  verbatim (`kC1FactoryRows`, `:324-336`) — `FactoryDefaultRowMatchesFreshInsert`
  asserts Default == the fresh insert and
  `CharacterRowsPairwiseDistinct` (`:1082`) the audition-regime distinctness;
  `test/src/chain_load_param_restore_tests.cpp:615-628` restores all six
  carriers; UiTestbed pins `C1ChorusStripShowsPresetBar`
  (`plugin/ui/testbed/SelfTests.cpp:6086` — the reveal + the 8-knob-grid /
  no-toggle pins, rewritten with the continuous Spread knob `61429bf0`).
  Engine/system detail: [c1-chorus](c1-chorus.md).

## Per-kind UI presets — the fetCompressor branch (2026-12-18)

FetCompressor joins the per-kind preset layer with its engine-pinned
three-axis system (commit `e52e637`; engine detail:
[compressor](compressor.md)):

- **Factory table is ENGINE-BUILT, never re-hardcoded:** the
  `presetFactoryTable` fetCompressor branch (`NodeView.cpp:6247`) loops
  `FetCompressor::kNumPresets` and builds each row from
  `presetForMode(p)` + `presetName(p)` — the six rows are
  **Studio / Vocal / Fat Bass / SnareSnap / Pump / AllFET**. Each row
  leads with the `fetPreset` label (order-safe: the fetPreset param
  branch only records the int and pushes nothing), then the 11 control
  keys in capture order: **fetRatio FIRST + fetThreshold SECOND** — the
  re-base law: a ratio detent change re-bases the threshold
  (`ProcessorChain.cpp:5007-5020`), so the threshold must land after the
  ratio or the captured one is clobbered; **Pump's 3/9 threshold is the
  discriminator** (pinned by
  `ChainRoundTrip.FetCompressorPresetPushOrderingIsRebaseSafe`,
  `test/src/effect_ui_scale_tests.cpp:885`). The first row (Studio) is
  byte-exact to the fresh-insert NSDMI (`PresetReseedContract`).
- **fetMode/fetDetect stay OFF the preset axis** (the axes are
  independent — `ChainModeAndPresetAxesAreIndependent`); the blurbs have
  no home in the table (Preset carries no help field) — they ride the
  gallery tile's preset popup only.
- **Capture** (`presetCapture`, `NodeView.cpp:5353`): the same 11 keys
  in the same order; fetMode/fetDetect are NOT captured; block-level
  mix/inputGain/outputGain never are.
- **Visibility:** fetCompressor joins the SECOND-chain shared reveal
  list (the node-strip preset-bar pattern; the type-line preset menu was
  retired in its favor — `typeB` stays hidden for the kind); the strip
  carries no header toggles, so the bar takes the header row unshifted.
- **User persistence:** saved user presets land in
  `fetCompressorPresets.json` automatically (`t3k::presets::Store::
  fileFor` = `kind + "Presets.json"`, `plugin/src/PresetStore.cpp:7-8`);
  per-kind presets carry NO save-contract obligations (missing keys are
  simply never applied).
- **Save-contract keys (append-only):** `fetDetect` (double 0..1),
  `fetMode` (int 0..7), `fetPreset` (int 0..5) ride ChainBlock +
  ChainItem, appended AFTER the eleven fet knob keys — save
  (`ProcessorState.cpp:632-634`), load with clamps + default 0
  (Classic/Linked/Studio) (`ProcessorState.cpp:1273-1275`), UI parse
  (`ChainState.cpp:702-708`); a pre-axes project loads with the exact
  fresh-insert face.
- **Law tests:** `test/src/fet_compressor_effect_tests.cpp` —
  `PresetReseedContract`, `ChainPresetPushLandsEveryRowValue`,
  `FactoryRowsLandInRowOrder`, `ChainModeAndPresetAxesAreIndependent`,
  `StateRoundTripModePresetNonLatching`; UiTestbed pins
  `FetCompressorStripShowsPresetBar` + `FetCompressorFactoryMenu`
  (`plugin/ui/testbed/SelfTests.cpp:6267`, `:6345`).

## The preset-bar reveal law + sibling repairs (2026-12-15)

`refreshModeLine` (`NodeView.cpp` — anchors move with kind additions,
locate by symbol) runs TWO if-chains over the kind: the first holds the
per-kind mode-line/knob branches (juneChorus, bbdChorus, vibrato, uniMod,
tapeEcho, bbdDelay, c1Chorus), the second holds the reverb-family-style list that
reveals the preset bar — the list as shipped: retroreverb, studioreverb,
rackreverb, studioChorus, springReverb, oceanReverb, ampTremolo, uniMod,
vibrato, phaser, rackDelay, **autowah**, **fetCompressor** (phaser +
rackDelay joined in the 2026-12-15 Default-row wave; autowah joined with
the kind itself; fetCompressor joined 2026-12-18 with its engine-built
six-row table — the retired type-line preset menu left in its favor). The four
preset buttons are hidden by default (no-leak rule) and only a reveal branch
shows them.

**The squash law (the bug class this closes):** a kind-branch reveal placed
in the FIRST chain was historically squashed by the final `else` of the
second chain, which re-hid `presetB` for every kind not on its list. The
fix (ampTremolo wave): the final `else` no longer hides the bar, and new
kinds either join the second-chain list or get their own reveal branch (as
tapeEcho does). UiTestbed pins prove the repaired state
(`plugin/ui/testbed/SelfTests.cpp`, anchors move with pin additions —
locate by test name): oceanReverb `:5837`, ampTremolo `:5924`, juneChorus
`:5985`, bbdChorus `:6031`, vibrato `:6074` (the no-header-toggles kind
has no clearance assertion), phaser `:6108` (added in the phaser wave),
tapeEcho `:6143`, bbdDelay `:6196`, autowah `AutoWahStripShowsPresetBar`
(added with the kind, 2026-12-15), c1Chorus `C1ChorusStripShowsPresetBar`
(added with the kind, 2026-12-17 — reveal + Spread-toggle clearance; pin
rewritten 2026-12-17 with the continuous Spread knob `61429bf0`: the
8-knob grid, no toggle), fetCompressor `FetCompressorStripShowsPresetBar`
(`SelfTests.cpp:6267`, added 2026-12-18 — reveal + the unshifted 15-knob
grid, no header toggles) and `FetCompressorFactoryMenu` (`:6345` — the
six factory rows and a Pump pick landing re-base-safe) —
TWELVE pins, each proven to FAIL
pre-fix. The autowah strip ALSO carries the direction CycleToggle, pinned
by a second selftest (help/a11y/identity writes + the cycle-vs-Presets
overlap regression).

**Sibling repairs shipped in the same wave:** the juneChorus, bbdChorus,
and bbdDelay preset bars were restored with their `layoutStripKnobs`
shifts (the header-slot block moves rackReverb/juneChorus/uniMod/bbdChorus/
bbdDelay rows right to clear the toggles); tapeEcho keeps its PP toggle
REMOVED (product call `e88b6ab0`) but its five routing toggles wrapped to
header row 2 per the user's product decision (pinned by the tapeEcho pin's
overlap assertion). The uniMod mode wave moved its mode selection into the
family menu and kept /2 + Fat in the header slot.
Verification standard: real-app `UiTestbed --capture` — TileShot strip PNGs
do NOT paint preset buttons for ANY kind, so they are not evidence.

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
the IC's product name). The vibrato wave's six preset names and four mode
blurbs are brand-free by construction (Law 9). Pre-existing product-name
blurbs in other effects' UI strings are outside those waves' scope.

## State size & the slim gate

`test/src/state_size_tests.cpp` guards serialized state size; together
with the shipped-presets gate above it keeps persistence lean. Presets
are plain files named after the preset (README.md:26), so the store
(`plugin/include/PresetStore.h`) and host-state compatibility
(`plugin/src/ProcessorState.cpp`) are the two load-bearing files.
