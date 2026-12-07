# Studio Delay block — multi-mode studio delay (new EFFECT kind)

A new `ChainBlockType::EFFECT` block (`EffectKind::StudioDelay`) that reproduces
the character of a 17-mode multi-mode studio delay. The DSP engine is a
self-contained module (`plugin/include/effects/studio_delay/StudioDelay.h` +
`plugin/src/effects/studio_delay/StudioDelay.cpp`) mirroring the existing
`Delay` block: model-less, produces the wet in place, the surrounding
In / EQ / Mix / Out machinery does the rest.

**Provenance / math source:** the reference 17-mode delay engine
analysis in the reference analysis corpus (the reference delay unit's engine
writeup — JUCE-implementable pseudocode: LCG noise-LFO delay modulation,
4-pt wobble driver, BBD `fc ∝ 1/T` law, 13-pole LP cascade, Schroeder allpass
diffusion, exp-quant soft-clip LUT, 3-band ducking, 8.24 fixed-point LFO,
polyphase pitch resampler).
Per the repo's analyzed-code rule, the engine uses that math directly (our own
naming/comments, no source attribution).

## The 17 modes (engine.md §6)
| # | name | character |
|---|---|---|
| 0 | Digital | clean comb + noise-LFO delay-mod trio + 13-pole LP cascade + allpass diffusion |
| 1 | Pitch | polyphase fractional resampler driven by noise-LFO voices (pitch-mod echo) |
| 2 | BBD | `fc ∝ 1/T` time↔tone law + per-pass loss |
| 3 | PitchDuck | BBD line + ducking |
| 4 | HiFi | 8.24 fixed-point LFO tables + AP-smoothed stereo + ramp diffusion |
| 5 | Tape | 4-pt LCG wobble + exp-quant soft-clip LUT + bias noise floor |
| 6 | BBDuck | tape family + ducking |
| 7 | RevPitch | allpass diffusion ×3 + 4-state AP ×8 + level follower + resonant LP |
| 8 | Ghost | biquad LP + noise-mod |
| 9 | LoFi | noise-LFO trio + soft-knee level follower + extra damping |
| 10 | DuckTape | tape family + gate/duck + extra AP diffusion |
| 11 | Clarity | ramp diffusion + ring-LP spread + mantissa sideband |
| 12 | ChromeTape | biquad LP + metallic tilt + mod |
| 13 | RichPitch | variable-tap fractional delay + allpass smoothing |
| 14 | PhaserDDL | phaser ladder (4 allpass sections) + delay |
| 15 | Quartz | sparse noise-LFO trio (crystalline) |
| 16 | Analog | biquad LP + 2-state AP (warm, smallest) |

Sub-variant axis (`+0x1e8` ∈ 0..4): 0 = main, 1–3 = formula-tuned twins,
4 = wide/double (deeper diffusion + modulation). Modeled here as a single
**Density** (0..4) knob — 0 = main, 4 = the wide path (doubled diffusion
voices + deeper mod). Sound-equivalence is the bar, not sample parity.

## Knob face (mirrors the Delay tile shape)
`Time · Fb · Tone · Mod · Width` + a 17-mode combo + a per-mode **Density**
sig knob (0..4). `Time` = delay ms (5..1000), `Fb` = feedback (0..0.9),
`Tone` = high-cut on the feedback (0..1), `Mod` = noise-LFO depth (0..1),
`Width` = stereo spread (0..1).

## Integration points (all touched)
1. `plugin/include/effects/studio_delay/StudioDelay.h` + `plugin/src/effects/studio_delay/StudioDelay.cpp` (engine, all 17 modes)
2. `plugin/include/ChainBlock.h` — `EffectKind::StudioDelay`, `effectKindToString/FromString`, `StudioDelay studioDelay;` member, param fields, `studioDelayParams()` mirror
3. `plugin/src/Processor.cpp` — audio dispatch + `prepareBlockForChainRate`
4. `plugin/src/ProcessorChain.cpp` — 4 state places (`BlockRow` + `copyLane` + `serializeChain`, `updateBlockParam` branches, `isEffectParam`/`isDiscreteEffect`)
5. `plugin/src/ProcessorState.cpp` — set/restore
6. `plugin/ui/model/ChainState.cpp` — `parseItem`
7. `plugin/ui/views/gallery/EffectParams.cpp` — `paramsFor`
8. `plugin/ui/views/gallery/EffectTile.cpp` — `numParams_`, 17-mode combo
9. `plugin/ui/views/gallery/AddTile.cpp` — the add-effect menu (reuses the delay icon + help key)
10. `plugin/ui/views/nodeview/NodeModel.cpp` — `kKindStudioDelay` + `kind()` branch + `paletteKinds()` (8→9 effect kinds) + `test/src/node_model_tests.cpp` (11-entry palette)
11. `plugin/CMakeLists.txt` + `plugin/ui/NativeUi.cmake` + `test/CMakeLists.txt`
12. `test/src/studio_delay_tests.cpp` + the `ChainRoundTrip` knob gate + a tail-audibility test + an all-17-modes bounded sweep

## Status
- [x] engine (all 17 modes) + full block wiring
- [x] DspTests green: 649 pass, all 8 `StudioDelayTest` pass (all-17-modes bounded
      sweep + dirac-echo + feedback-decay + tail-audibility + mod-wavers + params-clamp +
      latency). The 5 reverb failures (`SpringCompare.*`, `ReverbQuality.TableBaseline_SixModes`,
      `PlateFamily.DecayLawAcrossTheFamily`) are **pre-existing** — missing golden family
      data files (`rows.size()==0` / "need >= 3 family files present"), reproduced on the
      clean tree via `git stash` (no StudioDelay).
- [x] knob round-trip gate + tail-audibility (`StudioDelayTest.TailIsAudibleAtMaxDecay`)
- [x] UI selftest: every Gallery / Chain cross-lane / Readouts / ChainState::parse /
      paramsFor test passes. The single failure is `NAM Amp DSP / tone stack` (treb 1.014
      vs 0.984) — a tight FP-tolerance test in `amphead/` (untouched by this change),
      pre-existing.
- [ ] Windows exe staging (cross-compile; open — run `script/win-standalone.sh` on the
      Windows build host)
- [x] dsp-invariants.md record (StudioDelay mode laws + the tone-alpha^13 lesson below)
- [x] OpenWiki update (mode="update") — all 13 pages refreshed: the EffectKind enum claim, the DSP-test-suite claim (649 + the 8-test StudioDelayTest suite), a new StudioDelay invariants claim, a new param-wiring claim, the state-blob claim (9 studioDelay* fields), the per-effect engine list (studio_delay/StudioDelay.h), + the node-view/page claims documenting the add-menu + node-view wiring.
- [x] add-menu + node-view wiring (AddTile.cpp + NodeModel.cpp) — StudioDelay is pickable from the add-effect menu and shows as its own node (lighter teal, reuses the delay icon); the node-view palette grew 8→9 effect kinds (11-entry `paletteKinds()`).
