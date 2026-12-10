---
type: "Reference"
title: "Studio ReVerb"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-10T00:44:01.740Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-10T00:44:01.740Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-5fba7bd6fbd3028bb9aa2a86
    resource: repo://plugin/include/effects/reverb/plate/plate_engine.h
  - id: openwiki-source-a39b5bf3f0c2579fe0c85ecb
    resource: repo://plugin/include/effects/studioreverb/StudioReverb.h
  - id: openwiki-source-2e9c3b61befbb3c97dbac048
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/DattorroTank.cpp
  - id: openwiki-source-299ef9f6a154a9b8a1094a9b
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/FDNReverb.cpp
  - id: openwiki-source-3ff9c70f86bc8d0f4d1d0abf
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/SharedReverbEngine.cpp
  - id: openwiki-source-e2ed0a8913d4ef23ef8e1228
    resource: repo://plugin/src/effects/studioreverb/engine/PresetCalibration.hpp
  - id: openwiki-source-4bdd17c8c0e7320fcd0d1bbc
    resource: repo://plugin/src/effects/studioreverb/engine/SREngineCore.cpp
  - id: openwiki-source-4e2b9f1767fd26ee6dd8241a
    resource: repo://plugin/src/effects/studioreverb/engine/VoicingTables.hpp
  - id: openwiki-source-6922f44ba66fcb22426ea8b8
    resource: repo://plugin/src/effects/studioreverb/StudioReVerb.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-22db8812ec3771683e6a7ddc
    resource: repo://test/src/dat_probe_tests.cpp
---

# Studio ReVerb

`EffectKind::StudioReverb` — the 24-voice modelled reverb host. Host:
`plugin/include/effects/studioreverb/StudioReverb.h` (wrapper) +
`plugin/src/effects/studioreverb/StudioReVerb.cpp`; engine:
`plugin/src/effects/studioreverb/engine/` — **SREngineCore** over the
`legacy/` shared multiband engine tree and the `dsp/` own engines.

> **Attribution note (corrected 2026-12-09):** this page previously
> misattributed the Plate/DAT engines (`processDat`/`datApf` in
> `plugin/include/effects/reverb/plate/plate_engine.h`, the fix-wave
> legacy-law tests `PlateComb`/`SpringCompare`, `DatGuards` in
> `test/src/dat_probe_tests.cpp`) to Studio ReVerb. Those belong to the
> **separate 6-mode `EffectKind::Reverb`** (`plugin/include/effects/reverb/Reverb.h`,
> modes Plate/Spring/Room/Chamber/Hall/Digital, documented in
> `plugin/docs/reverb-modes.md`). Grep-verified: the studioreverb tree
> includes nothing from `effects/reverb/`. The plate/DAT content now lives
> with that effect's documentation, not here.

## Host + engine split

The host is split from the engine: **SREngineCore / EngineConfigTables /
ParamTables** plus `dsp/` and `legacy/` subtrees. **`Params` is a
13-parameter positional aggregate** (`mode, decay, pre, size, diffusion,
loCut, hiCut, tone, width, modRate, modDepth, duck, space`) mirrored in
ChainBlock — the house law, order is the save-compat contract; every
other consumer (state save/restore, UI `ChainState`, `BlockRow`,
preset capture) is name-keyed, so the positional contract is confined to
the single `ChainBlock::studioReverbParams()` aggregate.

**SRVERB2** is the repo's **own internal shorthand** ("Studio ReVerb 2",
SREngineCore.cpp) — kept everywhere; it is not a vendor token.

## Signal path

`StudioReverb::process()` copies in/out into stereo scratch, applies the
per-lane Haas width offset (mono lanes only), and calls
`SREngineCore::processBlock()`; the house chain blend applies
`mixScale()` (space-dependent wet share) once at the block mix
(`Processor.cpp`), with the engine's own `Mix` forced to 1.0 (100% wet)
inside the wrapper. Per-voice chain order: engine render → early fields
→ octave trim → stereo bands → band limit → ducker → equal-power wet/dry
mix (`MixSmoother`, sin/cos law, 2 ms smoothing). Threading: `prepare()`
takes the host's max block size (plumbed via `chainDomainBlockSize()`
since 2026-12-09; the old 8192 hardcode would truncate oversized host
blocks); `setParams()` runs on the message thread serialized against the
audio thread by `chainMutex`, and engine params cross as relaxed
`std::atomic<float>`.

## 24 modes → engines

Mode *i* = `kVoiceNames[i]` = `factoryVoices()` order, with
`kOwnEngineByName` remaps:

| Modes | Engine |
|---|---|
| 0 Plate, 15 Ambience | AccurateHall (FDN) |
| 1, 3 (plates) | SectionPlate (own SectionReverbEngine) |
| 2 Dark Plate, 11 Small Room | Dattorro |
| 4 Surf '63 Spring | Spring |
| 5 Bright Hall, 7 Cathedral, 8 78 Digital | DenseHall |
| 6 Hall, 12 Medium Room | ParallelMultiband |
| 9 79 Chamber | QuadTank |
| 10 Chamber | Chamber (own SectionReverbEngine) |
| 13, 17 (rooms) | Room (own SectionReverbEngine) |
| 14 Tiled Room | TiledRoom composite |
| 16 80s Gated | legacy NonLinearEngine |
| 18 Black Hole, 19 Deep Blue Day | Shimmer |
| 20–23 Nonlinear S/M/L/Huge | NonLinBurstEngine (own) |

Unreachable engine slots remain for save-compat (enum values frozen):
DattorroVintage (1), SixAPTank (2), standalone FDN (4), ReverseRoom (9)
— dead weight, deletion deliberately deferred (2026-12-09 user decision).

## Space selector

`space` 0/1/2 = Tight/Normal/Lush scales decay/pre-delay ranges and the
wet share (`mixScale()`); **Lush is bit-identical to the block before the
selector existed**, which is why the state-restore fallback for saves
lacking `studioReverbSpace` is 2.0 (Lush) since 2026-12-09 — legacy
dev-build saves restore to the sound they were saved with.

## Freeze semantics (2026-12-09 audit fixes)

`SharedReverbEngine` gates **every fresh-input bus** while frozen — early
reflections, sparse field, diffuse ER, the refl-tap/etap `dryMono` feed,
the sustain limiter, and the early-tank duck all read a zero feed
(`frozenZero_`) instead of the live input, so the held tail owns the
output and drains cleanly; non-frozen paths are bit-identical by
construction. Known limitations (documented, deliberately not fixed in
the audit batch): freeze is **not exposed** in the wrapper `Params`, and
the own engines have incomplete freeze semantics — `algorithmFreezes()`
returns false for SectionReverb modes (real loops, no freeze API) and
Spring/legacy-NonLinear freeze differently (live sustain / gate retrigger
respectively).

## Wrapper hardening (2026-12-09 audit batch)

- **Fresh-block re-arm:** `addEffectBlock` pushes the block's stored
  params into the freshly prepared engine pre-splice — a new block no
  longer renders raw factory defaults against ChainBlock UI defaults.
- **NaN guards:** all 12 float params pass `std::isfinite` in `setParams`
  (fallback = last applied value); `std::clamp` alone passes NaN through.
- **No output clamp:** the wet signal is no longer hard-clamped to ±1 —
  factory gain trims (up to +7.6 dB) legitimately exceed it; engines
  carry their internal safety clips.
- **Haas SR compensation:** the lane offset max scales with
  `sampleRate/48000` (12 samples @ 48 kHz, bit-identical), clamped < 64
  (ring invariant); the ring write is ungated so width=0 → width>0 no
  longer replays stale audio.
- **Damping smoothing:** FDN and Dattorro damping biquads ramp
  coefficients over one block (zipper-free fast sweeps; bit-identical
  steady state); SectionReverb `crossPole` rides the same ramp; the
  ModulatedDamping LUT's release-build safety is a runtime safe-slot
  fallback, not an `assert`.

## Stereo image

`StereoBands` (LR4 crossovers at 300 Hz / 5 kHz) provides per-band width
tilt. Rows: Small Drum Room (uniform 0.969), **Deep Blue Day
{0.95, 0.95, 0.77}** (mono-ish highs over a decorrelated tail, per its
factory-row intent), **Black Hole {0.901 ×3}** (broadband, per the
factory correlation note), **Bright Hall {0.969 ×3}** (uniform). Added
2026-12-09 — the engine capability predated the rows.

## Mod defaults — single source

The voice-0 modulation seeds (`srverbVoice0ModRate01()` /
`srverbVoice0ModDepth01()` in `ChainBlock.h`) are the single source of
truth; the UI `ChainState` mirrors and `BlockRow` forward to them since
2026-12-09 (they previously hardcoded stale 0.25/0.4 literals). The DSP
state deliberately does **not** persist modRate/modDepth — they re-seed
from the voice on every restore.

## Tests

`test/src/studio_reverb_tests.cpp`, `studio_reverb_sweep_tests.cpp`
(all 24 voices × 3 spaces × 11 knobs, liveness + bounded + tail-decay),
`studio_reverb_voice_mod_tests.cpp`, `studio_reverb_state_restore_tests.cpp`
(save-blob round trip, mod re-seed policy),
`studio_reverb_small_room_wild_tests.cpp`. Run:
`make -C build/test DspTests -j12` then
`build/test/DspTests_artefacts/RelWithDebInfo/DspTests --gtest_filter='StudioReverb*'`.
Untested (known gaps): freeze behavior, NaN rejection, sample-rate
switching, mono/Haas-lane output.
