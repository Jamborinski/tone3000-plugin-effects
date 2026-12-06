---
type: quickstart
title: Quickstart
description: What TONE3000 is — a cross-platform JUCE audio plugin that loads Neural Amp Model (NAM) captures and impulse responses (IRs) from the TONE3000 catalog or local files into a user-built signal chain — and how to configure, build, and test the repo.
tags: [quickstart, build, audio-plugin, nam, impulse-response, cmake, dsp-tests]
sources:
  - id: openwiki-source-5f5b95b3d6a215fa02ceb945
    resource: repo://.env.example
  - id: openwiki-source-8037e2358a2c4f9b2c722a11
    resource: repo://AGENTS.md
  - id: openwiki-source-d44494ef3e497fea81240ef8
    resource: repo://CMakeLists.txt
  - id: openwiki-source-3b8dd0f00b19b1100dcc6f63
    resource: repo://docs/agents/audio-testing.md
  - id: openwiki-source-7bffef5a8b4bf505c090b70d
    resource: repo://docs/agents/dsp-invariants.md
  - id: openwiki-source-54aa3f4134fa6c214762f246
    resource: repo://docs/agents/windows-build.md
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-645fcec1d0779d4d397d8ec7
    resource: repo://plugin/include/effects/bbd_delay/BbdDelay.h
  - id: openwiki-source-448b86c03d63a1d21ea5a1a9
    resource: repo://plugin/include/effects/chorus/StudioChorus.h
  - id: openwiki-source-049a1a9d6c7ec69906f355f6
    resource: repo://plugin/include/effects/rackdelay/RackDelay.h
  - id: openwiki-source-5fba7bd6fbd3028bb9aa2a86
    resource: repo://plugin/include/effects/reverb/plate/plate_engine.h
  - id: openwiki-source-59247f1e8aecef9a69f7ccae
    resource: repo://plugin/include/effects/reverb/plate/types/Reverb_DAT.h
  - id: openwiki-source-d4b9a9adb1644505c083378b
    resource: repo://plugin/include/effects/reverb/Reverb.h
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
  - id: openwiki-source-e4365ca02a1b8951032d1dbc
    resource: repo://plugin/include/effects/unimod/UniMod.h
  - id: openwiki-source-809e616f122232e2cc2ced5c
    resource: repo://plugin/src/effects/chorus/StudioChorus.cpp
  - id: openwiki-source-0990ca38da8cea2f8bdadb74
    resource: repo://plugin/src/effects/junechorus/JuneChorus.cpp
  - id: openwiki-source-5186bd24a441e7b192a3ced3
    resource: repo://plugin/src/effects/rackreverb/RackReverb.cpp
  - id: openwiki-source-b7df18b6d21a22dab7962371
    resource: repo://plugin/src/effects/unimod/UniMod.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-e592877ce1adba0c2539910f
    resource: repo://plugin/ui/NativeUi.cmake
  - id: openwiki-source-01229dcf87d08fe26802a88a
    resource: repo://plugin/ui/README.md
  - id: openwiki-source-3f6e8a6ed2edd60ef99f8565
    resource: repo://plugin/ui/testbed/CMakeLists.txt
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-23775c3de52f3ab95a13cb8b
    resource: repo://README.md
  - id: openwiki-source-88584cf10e435bc9ae271488
    resource: repo://script/signing/sign-exe.sh
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-2e86156505dd09c0183e033d
    resource: repo://script/win-standalone.sh
  - id: openwiki-source-4b8e7dce368774e92d99ea30
    resource: repo://test/CMakeLists.txt
  - id: openwiki-source-135fd5475ae3ef858ee7c33d
    resource: repo://test/src/rack_delay_tests.cpp
  - id: openwiki-source-e978ad510517ea8df9f682c9
    resource: repo://test/src/rack_reverb_tests.cpp
  - id: openwiki-source-f86508f43b660a411b21ae42
    resource: repo://test/src/studio_chorus_tests.cpp
  - id: openwiki-source-e64abcf08d0a00570997e629
    resource: repo://test/src/uni_mod_tests.cpp
generated: { by: "pi", at: "2026-12-05T23:52:38.436Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-05T23:52:38.436Z
---

# TONE3000

A JUCE 9 audio plugin (VST3, AU, CLAP, LV2, Standalone, plus iOS Standalone) that
loads **Neural Amp Modeler (NAM) A2/A3 captures** and **cabinet IRs (`.wav`)**
from the [TONE3000 catalog](https://www.tone3000.com) or from local files,
stacks them into a user-built signal chain, and applies per-block EQ, gain,
and mix. The UI is JUCE/C++ (namespace `t3k::ui`) drawn natively on every
platform — no browser engine, no web runtime, no extra install.

Processing comes from two in-tree C++ dependencies:
**NeuralAmpModelerCore** (`plugin/NeuralAmpModelerCore`) for the neural amp
model, and **AudioDSPTools** (`plugin/AudioDSPTools`) for resampling.
DSP is C++20.

## Repo layout, top level

| Directory / file | What it is |
|---|---|
| `plugin/include/`, `plugin/src/` | The processor and the DSP blocks (NAM, IR, Effect) |
| `plugin/ui/` | The native JUCE UI (namespace `t3k::ui`) — see `plugin/ui/README.md` |
| `plugin/ui/testbed/` | Standalone testbed app: renders `PluginRoot` on mock backend, pixel-diffs, `--selftest` |
| `plugin/NeuralAmpModelerCore/` | In-tree NAM DSP (fetched / hand-populated) |
| `plugin/AudioDSPTools/` | In-tree AudioDSPTools (resampling, wav, dsp) |
| `plugin/docs/` | Design notes per DSP block (reverb-modes.md, delay-modes.md, oversampling.md, …) |
| `docs/agents/` | Per-area rule corpus the agent must read before editing (dsp-invariants, ui-wiring, windows-build, …) |
| `test/`, `test/src/` | GoogleTest DSP suite (DspTests) that compiles the real plugin sources |
| `test/files/` | Fixture NAM models + IR WAVs (a2-amp-test.nam, cab-ir-test.wav, reverb-ir-mono/stereo wavs, em240-gold-plate-5s.wav) |
| `tools/` | `preset_tool.cpp` (regenerates shipped factory presets) |
| `script/test-dsp.sh` | One-liner: configure-if-needed → build → run DspTests |
| `CMakePresets.json`, `CMakeLists.txt` | CMake 3.22+ project (C++20, MSVC /MT static on Windows, Linux toolchain, iOS presets) |
| `.env.example` → `.env` | CMake configure-time keys (`T3K_PUBLISHABLE_KEY`, `T3K_API_DOMAIN`, `T3K_UPDATE_NOTICE`) — the plugin reads them via the generated `T3kConfig.h` |
| `VERSION` | Single source of truth for the plugin version; CMake reconfigures on change |

## Configure a build

Requirements: CMake ≥ 3.22.1, Git, a C++20 compiler (Xcode / MSVC / GCC-15+
/ Clang), and (on Linux) the dev packages listed in
`.github/workflows/build.yml` (`libgtk-3-dev`, `libasound2-dev`,
`libjack-jackd2-dev`, `libcurl4-openssl-dev`, X11 `-dev` set).

```sh
# 1. Submodules / in-tree dependencies
git submodule update --init --recursive

# 2. Configure (JUCE + FreeType + googletest are fetched into libs/ on first configure)
# Windows: use MSVC or the MinGW toolchain documented in docs/agents/windows-build.md
# Linux (recommended): use the project toolchain file
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/linux-toolchain.cmake

# Optional switches
#   -DHEADLESS=ON                       headless / no-GUI target
#   -DBUILD_AAX=OFF -DBUILD_LV2=OFF     drop formats you don't need
#   -DT3K_BUILD_UI_TESTBED=ON           add the UiTestbed app (scenario captures, pixel diffs)

# 3. Build
cmake --build build
```

Artefacts land under `build/plugin/TONE3000_artefacts/<config>/<format>/`.
Standalone lives at `build/plugin/TONE3000_artefacts/Release/Standalone/`.

**Linux runtime deps** (the release tarball's `install.sh --check` verifies):
GTK3 (file dialogs), ALSA, fontconfig, X11, and libcurl (loaded lazily by
SONAME — no `-dev` package needed on an end-user machine).

**FreeType is deliberately static** — built from source (CPM-pinned in the
root `CMakeLists.txt`) and linked into every Linux GUI binary with local
symbols. The reason: hosts like Ardour / Mixbus bundle an older FreeType in
`/opt/<host>/lib`, and resolving our 2.13 imports against their Debian-11
copy dies with `undefined symbol: FT_Get_Paint` (issue #181).

## TONE3000 account key (required for the cloud-browse feature)

The plugin reads `.env` (or `.env.local`, or an env variable) at
**configure time** into the generated `T3kConfig.h`.
Minimum required key:

```sh
# .env     (copy .env.example)
T3K_PUBLISHABLE_KEY=t3k_pub_...        # TONE3000 > Settings > API Keys
# Optional:
# T3K_API_DOMAIN=https://staging.tone3000.com
# T3K_UPDATE_NOTICE=true
```

Sign-in opens the system browser; the redirect URL is
`http://localhost:<ephemeral-port>/` and is auto-allowed for publishable
keys. The publishable key is the OAuth client ID; the token pair is stored
in the UiPrefs file per user.

## Run it

**Standalone:**

```sh
cd build/plugin/TONE3000_artefacts/Release/Standalone
open ./TONE3000.app       # macOS
./TONE3000                # Linux
./TONE3000.exe            # Windows
```

**Install into a DAW** (same folder the official installer writes to):

```sh
./script/install-plugin.sh VST3          # macOS / Linux
./script/install-plugin.sh VST3 Debug    # Debug build
```

| OS      | Format | Default install folder |
|---|---|---|
| macOS   | VST3   | `~/Library/Audio/Plug-Ins/VST3/` |
| macOS   | CLAP   | `~/Library/Audio/Plug-Ins/CLAP/` |
| Windows | VST3   | `C:\Program Files\Common Files\VST3\` |
| Linux   | VST3   | `~/.vst3/` |
| Linux   | LV2    | `~/.lv2/` |

Rescan the DAW afterwards.

## DSP tests (the fast loop)

```sh
./script/test-dsp.sh                        # everything in the suite
./script/test-dsp.sh 'ChainOversampler*'    # gtest filter
```

That's: configure-if-needed → `cmake --build build --target DspTests` →
`build/test/DspTests_artefacts/.../DspTests`.

The suite compiles **the real plugin sources** (not copies) against the
fixtures in `test/files/`. It only pulls in a few UI files (`plugin/ui/core/
Labels.cpp` the `KnobScale` readout formatter, the node model
`views/nodeview/NodeModel.cpp` + `model/ChainState.cpp`, and the shared knob
table `views/gallery/EffectParams.cpp` — the latter two added by the node-view
closeouts), so a green DspTests does not prove the UI links.

## UI testbed (optional, UI iteration)

```sh
cmake -S plugin/ui/testbed -B build-ui -DCMAKE_BUILD_TYPE=Debug
cmake --build build-ui -j
# Run the app; use --selftest, --bench, or --compare <golden>
```

See the working guide in `plugin/ui/README.md` and the design record in
`plugin/docs/native-ui.md`. Since 2026-10-18 (`f0b06d4`) the testbed also
hosts a supplemental **juce-end-to-end** layer (`--e2e-test-port=N` +
`e2e/node-drag.js`) — an addition, not a replacement, for the testbed gates
(see `/openwiki/systems/ui/page.md` and
`/openwiki/systems/ui/node-view.md`).

## Windows (MinGW cross-compile)

Standalone `.exe` staging is in `script/win-standalone.sh`, and the
authoritative reference is `docs/agents/windows-build.md`. Staging produces
`TONE3000-win-YYYYMMDD-HHMMSS` (run-timestamp name only, no descriptive
suffix — user preference). ASIO is a hard requirement for the plugin; Wine
is available on this machine for smoke-testing the staged exe.

## Where to go next

- **Audio path** — `openwiki/architecture/audio-path.md`: the 48 kHz
  chain-domain boundary, oversampling, dual lanes, `ChainBlock` types, wet
  fades, and the IR base-rate island.
- **NAM / model loading** — `plugin/include/NamEngine.h`,
  `plugin/src/ProcessorModelLoader.cpp`.
- **IR + BudgetConvolver** — `plugin/src/effects/conv/BudgetConvolver.cpp` for the
  long-IR OLA-tail schedule; `test/files/cab-ir-test.wav` for the fixture.
- **Built-in effects** — per-effect under `plugin/include/effects/` (e.g.
  `effects/reverb/Reverb.h` with one engine header per mode family —
  `digital/comb_engine.h` (the Digital comb base), `digital/Reverb_Plate.h`
  (legacy comb-plate arm), `plate/plate_engine.h` (DAT Dattorro tank),
  `spring/Reverb_Spring.h`, `room/Reverb_Room.h`, `chamber/Reverb_Chamber.h`,
  `hall/Reverb_Hall.h`, `shared/Reverb_SharedMod.h` — plus thin type wrappers
  at `digital/types/Reverb_DIG.h` and `plate/types/Reverb_DAT.h` (engine/wrapper
  split),
  `effects/conv/ConvolutionReverb.h`, and the compressor host
  `effects/compressor/Compressor.h` with one engine header per mode family —
  `vca/Compressor_Vca.h`, `tube/Compressor_Tube.h`, `opto/Compressor_Opto.h`,
  `fet/Compressor_Fet.h`, `varimu/Compressor_VariMu.h` — plus thin type wrappers
  at `<mode>/types/Compressor_<Mode>.h` (engine/wrapper split, commit 3ffb35b;
  the per-block `compType` field selects the mode's sub-type, 1 per mode today),
  `effects/conv/ConvolutionReverb.h`, the single-engine
  `effects/wave/Wave.h` (440 Hz tone generator, 5 shapes),
  `effects/volume/Volume.h` (±24 dB output gain, 2026-10-22 commit 6813cb5), and the single-engine
  `effects/bbd_delay/BbdDelay.h` (a reference BBD analog delay — the
  time-warble + high-frequency-loss + tanh-saturation BBD core, 8 knobs, Haas-lane
  stereo width; see `openwiki/systems/bbd-delay.md`), the single-engine
  `effects/tapeecho/TapeEcho.h` (a three-head tape delay — 1x/1.9x/2.75x read
  heads on a 40-500 ms Time scale, wow & flutter, age-driven noise/dropouts —
  plus a parallel `SpringReverb` tank in Standard/Tape mode; see
  `openwiki/systems/tape-echo.md`), and the single-engine
  `effects/studioreverb/StudioReverb.h` (a 24-voice modelled reverb with
  Tight/Normal/Lush space voicing; see `openwiki/systems/studio-reverb.md`),
  and the single-engine `effects/junechorus/JuneChorus.h` (a dual-voice studio
  chorus modeled on the June-60 — per-voice circular delay + triangle-LFO-swept
  read + 1-pole LP, 13 params, a node-strip 7x2 face with M1/M2 voice toggles,
  and a Lucide June-60 icon; see
  `openwiki/systems/june-chorus.md`), the single-engine
  `effects/chorus/StudioChorus.h` (a modulated-delay stereo chorus with a
  Lagrange 5th-order fractional-delay read — 10 genuinely distinct topologies
  (Standard/Subtle/Deep/Vintage/Wide/Ensemble/Organic — displayed "Flutter"/Rotary/
  Shimmer/Throaty), 12 stored params including the
  Delay and HPF knobs, a reverb-style preset-loader mode interface, and a
  dedicated ce-chorus icon; see `openwiki/systems/studio-chorus.md`), the single-engine
  `effects/unimod/UniMod.h` (a clean-room grey-box uni-vibe optical-modulation
  block — staggered photonic cells, vactrol-law LDRs, Chor/Vib modes, Fat
  toggle; see `openwiki/systems/uni-mod.md`), and the
  `effects/bbdchorus/` + `effects/studio_delay/` + `effects/rackdelay/` +
  `effects/rackreverb/` families (see their systems pages below))
  together with
  `docs/agents/dsp-invariants.md` for the CONSIDERED &
  DECLINED contracts.
- **BBD Delay block** — `openwiki/systems/bbd-delay.md`: the reference
  BBD analog delay engine (the 8 knobs, the monotonic Butterworth damper bank,
  the causal 64-tap FIR read, the tanh soft-clip, the cold-start glide fix and
  the 2026-12 defaults) and its chain/UI integration.
- **BBD Chorus block** — `openwiki/systems/bbd-chorus.md`: the
  jpcima/ensemble-chorus BBD port (6-line bucket-brigade engine, Clarity/Clean
  laws, the 2026-12 audio-defect wave: Clarity liveness + `bbdChorusClarityLiveV1`
  migration, onset blowup fix, ensemble detune, authenticity noise/rails).
- **Studio Delay block** — `openwiki/systems/studio-delay.md`: the 17-mode
  modelled studio delay (2π corner fix, noon transparency, Tone revival, BBD
  fc∝1/T law, unity tape clip, the Q<1 loop-gain stability rule, T1-T4 tap
  buttons, Digital/Mod/Analog/Duck menu groups).
- **Rack Delay block** — `openwiki/systems/rack-delay.md`: the 24 kHz companded
  multi-tap delay (fractional click-free tap reads, 270/513/743 ms defaults,
  the vintage-first Vint latch, the dead-24k writeInv fix).
- **Rack ReVerb block** — `openwiki/systems/rack-reverb.md`: the 21-mode
  algorithmic reverb on the vendored WetReverb core (Vint hi-fi-first latch,
  the dead-24k contract pin, matched dither, per-mode level normalization,
  the IR null-matching harness).
- **Tape Echo block** — `openwiki/systems/tape-echo.md`: the three-head tape
  delay (1x/1.9x/2.75x heads, 40-500 ms Time scale, tempo sync detents) with a
  parallel SpringReverb tank (Standard/Tape modes), and its chain/UI
  integration (10-knob face, H1/H2/H3/Rev/Sync toggles).
- **Studio ReVerb block** — `openwiki/systems/studio-reverb.md`: the 24-voice
  modelled reverb (Tight/Normal/Lush space voicing, per-voice mod re-seeding on
  mode change, host 0..1 → DSP mapping via `dspFromHost`) and its chain/UI
  integration.
- **June Chorus block** — `openwiki/systems/june-chorus.md`: the dual-voice
  studio chorus modeled on the June-60 (per-voice circular delay +
  triangle-LFO-swept read + 1-pole LP, 13 params, the node-strip 7x2 face with
  M1/M2 voice toggles, the mono-chain vs stereo-lane law, the M/S width, and the
  Lucide June-60 icon) and its chain/UI integration.
- **Studio Chorus block** — `openwiki/systems/studio-chorus.md`: the
  modulated-delay stereo chorus (Lagrange 5th-order fractional-delay read) with 10
  genuinely distinct DSP topologies (Standard/Subtle/Deep/Vintage/Wide/
  Ensemble/Organic — displayed **Flutter**/Rotary/Shimmer/Throaty), 12 stored params
  (incl. the Delay 2-35 ms and HPF 20-500 Hz knobs), the reverb-style
  preset-loader mode combo, loudness-equalised presets, click-free mode switching,
  the node-strip 2x7 face, and the ce-chorus icon; also records the session-wide
  stereo-width convention ("scheme (a)": 0 = mono, 0.5 = native, 1 = extended)
  and the Width -> "Spread" face-label rename across effects.
- **UniMod block** — `openwiki/systems/uni-mod.md`: the clean-room grey-box
  uni-vibe optical-modulation effect (staggered photonic cells, vactrol-law
  LDRs, Chor/Vib mixer law, drama-tuned character guards, the Fat toggle and
  its measured mix² audibility ceiling).
- **Stereo width/spread lanes** — `openwiki/systems/stereo-width-lanes.md`: the
  `setSpreadLane()` per-lane desync that makes the width/spread knobs real in the
  1-ch-per-lane chain (Haas offset vs per-lane flip vs M/S pan).
- **Knob-to-DSP wiring** — `plugin/ui/core/KnobScale.h`,
  `plugin/ui/services/ParamBinding.h`, and `docs/agents/ui-wiring.md` for
  the "four state places" rule on new block fields.
- **Presets** — `.t3kpreset` framing in `plugin/include/PresetFile.h`,
  `plugin/include/PresetManager.h`, `tools/preset_tool.cpp`.
- **TONE3000 Cloud session** — `plugin/ui/services/Tone3000Session.h`,
  `Tone3000Client.h`, `ConnectionGate.h`.
- **Native UI** — `plugin/ui/views/PluginRoot.h`, `plugin/ui/NativeEditor.h`,
  and the working guide at `plugin/ui/README.md`.
- **DSP test suite detail** — `openwiki/build-and-ops/dsp-test-suite.md`.
- **Windows release** — `openwiki/build-and-ops/windows-release.md`.
- **Reverb (built-in, six modes + Digital subtype host)** —
  `openwiki/systems/effects-invariants.md` for the per-mode law invariants
  (Plate /"140" air/body/onset/wash/bloom constants, the 2026-10-16 P2.1
  density-uplift pass (kPlateDecayLift 1.15 / kPlateFbCeilingUp 0.965),
  the P2.3 Room and P2.4 Chamber density passes, and the Digital subtype
  host (DIG/SPR/PLT/SML/CHM/HAL, the `typeLawMode` map, the landing
  contract).  The 2026-10-16 ticket lives at
  `docs/tickets/complete/reverb-budget-quality-uplift.md` (moved to
  complete/ on close-out).
