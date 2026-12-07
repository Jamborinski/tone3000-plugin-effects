---
type: "Reference"
title: "Quickstart"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-5f5b95b3d6a215fa02ceb945
    resource: repo://.env.example
  - id: openwiki-source-d44494ef3e497fea81240ef8
    resource: repo://CMakeLists.txt
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-23775c3de52f3ab95a13cb8b
    resource: repo://README.md
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-2e86156505dd09c0183e033d
    resource: repo://script/win-standalone.sh
  - id: openwiki-source-d4bd04f9a0c0694509e3ef11
    resource: repo://THIRD-PARTY-NOTICES.md
---

# Quickstart

Build, run, test, and ship entry points — with this machine's constraints.

## Identity (one paragraph)

TONE 3000 is a **JUCE-based guitar/bass plugin** (VST3 / AU / CLAP / LV2 /
Standalone) that loads **Neural Amp Modeler (NAM) captures** and **IRs**
alongside a built-in effects suite (**25 EffectKinds**,
`plugin/include/ChainBlock.h`) with a native JUCE UI. Attributions for
third-party code ship in `THIRD-PARTY-NOTICES.md`.

## Navigate

- **`/openwiki/quickstart.md`** — this page.
- **`/openwiki/architecture/`** — audio-path, param-chain-wiring (+ index).
- **`/openwiki/build-and-ops/`** — dsp-test-suite, ui-testbed,
  windows-release (+ index).
- **`/openwiki/systems/`** — every effect kind, the UI pages, and the
  cross-cutting law pages (effects-map, effects-invariants,
  stereo-width-lanes, presets-persistence, cloud-services).

## Build

```bash
cmake -B build && cmake --build build --parallel 12
```

**Machine law: never bare `-j`/`-j32`** — 32× cc1plus on JUCE-class code
OOM-kills the cgroup. `script/win-standalone.sh` hardcodes
`--parallel $(nproc)`, so run it under `taskset -c 0-11` (the
nproc-shim workaround) to keep the −j12 cap.

## Test

```bash
./script/test-dsp.sh              # default tier — 1263 TESTs, 6 shards
BENCHMARK_TESTS=1 ./script/test-dsp.sh   # opt-in benchmark tier
```

UI testbed: `xvfb-run` + `UiTestbed --selftest` / `TileShot --dump
--size` (goldens need human re-approval).

## Ship

Windows standalone: the `generate-windows-build-and-host-via-lan` flow —
build into `dist-win/TONE3000-win-<ts>/`, host `dist-win/` over the LAN
(fixed port 8799, detached `python http.server`, pid file — **never kill
an existing listener**), verify with curl, hand the direct exe link.
`.env.example` carries the cloud/staging vars (`T3K_PUBLISHABLE_KEY`
required, `T3K_API_DOMAIN`, `T3K_UPDATE_NOTICE` off; Windows staging
`T3K_TOOLCHAIN`, `T3K_SIGN*` off).
