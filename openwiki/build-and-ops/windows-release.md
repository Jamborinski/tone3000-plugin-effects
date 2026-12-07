---
type: "Reference"
title: "Windows release pipeline"
openwiki_generated: true
sources:
  - id: openwiki-source-bc80a91a0a263d4e447ce23f
    resource: repo://.agents/skills/generate-windows-build/SKILL.md
  - id: openwiki-source-5f5b95b3d6a215fa02ceb945
    resource: repo://.env.example
  - id: openwiki-source-d44494ef3e497fea81240ef8
    resource: repo://CMakeLists.txt
  - id: openwiki-source-54aa3f4134fa6c214762f246
    resource: repo://docs/agents/windows-build.md
  - id: openwiki-source-2fd41bd6f4a339a3426f657d
    resource: repo://plugin/include/effects/studiocompressor/engine/MultiCompBusLaw.hpp
  - id: openwiki-source-fdb566c6afde59f98ce65e03
    resource: repo://plugin/include/effects/studiocompressor/engine/MultiCompParams.hpp
  - id: openwiki-source-88584cf10e435bc9ae271488
    resource: repo://script/signing/sign-exe.sh
  - id: openwiki-source-2e86156505dd09c0183e033d
    resource: repo://script/win-standalone.sh
  - id: openwiki-source-772b9af726ffc9290c13d3d6
    resource: repo://test/src/studio_delay_audit_probe.cpp
generated: { by: "pi", at: "2026-11-24T21:29:17.574Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:03:07.360Z
---

# Windows release pipeline

TONE3000 ships a standalone Windows `.exe` cross-compiled with MinGW (the
shipped Windows build; native MSVC on Windows is a separate, untested path). On
this box the cross-compile runs on a **standalone Linux machine (NOT WSL)**: the
system MinGW is `/usr/bin/x86_64-w64-mingw32-g++`. The single source of truth for
the full **build → stage → verify → host** flow is the repo skill
`.agents/skills/generate-windows-build/SKILL.md` — read it before building.
`docs/agents/windows-build.md` carries the deeper detail.

## The build tree

`build-win/` is a pre-configured CMake build tree: `CMAKE_SYSTEM_NAME=Windows`,
the **system** `x86_64-w64-mingw32-g++` (from `/usr/bin/`), Unix Makefiles,
Release. A plain build just works:

```bash
cmake --build build-win --target TONE3000_Standalone   # also TONE3000_VST3
# artifact: build-win/plugin/TONE3000_artefacts/Release/Standalone/TONE3000.exe
```

### Reconfigure if sources changed (the gotcha)

A plain build does **NOT** pick up a new/removed `.cpp`/`.h` — the source list in
`plugin/CMakeLists.txt` is evaluated at **configure** time. After adding or
removing an effect, reconfigure first (fast, reuses the cached toolchain — no
re-download):

```bash
cmake -S . -B build-win
```

Skip this only when you changed the *contents* of existing files. When in doubt,
run it — it's cheap.

## The exe is self-contained (static MinGW runtime)

Verify: `file` → `PE32+ executable … x86-64`; `objdump -x | grep 'DLL Name'` →
only Windows API DLLs (kernel32, d3d11, dwmapi, …), **no** `libstdc++*`,
`libgcc*`, or `libwinpthread*`.

## Two configure-time patches — keep, never delete

ROOT `CMakeLists.txt` carries two idempotent workarounds for MinGW:

- **`T3K_MINGW_ASIO_SEH`** — the ASIO SDK's C-style SEH (`__try/__except`) is not
  accepted in C++ under MinGW; it is patched to `if/else`
  (`juce_audio_devices/asio/WINASIO.cpp`). ASIO cannot load without it.
- **`T3K_MINGW_DWRITE_CRP`** — the MinGW DirectWrite header hides the 6-arg
  `IDWriteFactory::CreateCustomRenderingParams` behind the interface's COM vtable;
  the call is routed through the base interface (patched in
  `juce_graphics/fonts/juce_DirectWriteTypeface.cpp`).

Related MinGW constraint: its libstdc++ has **no** `std::tanhf`/`std::floorf` —
the codebase uses `std::tanh(x)`/`std::floor(x)` with `float` args instead. A
Windows-only build error `no matching function for 'tanhf'` is this.

## ASIO is a hard requirement

**ASIO is a HARD user requirement — never ship it off.** It is ON by default via
JUCE's bundled ASIO SDK (no external SDK to install). If a build lost it, fix the
build. Static proof it is compiled in:
`strings TONE3000.exe | grep -i ASIOAudioIODevice`.

## Build + stage (the helper script)

```bash
bash script/win-standalone.sh
```

It loads `.env`, builds `TONE3000_Standalone`, confirms the artifact + computes
an md5, prints the git branch + HEAD for provenance, and stages the exe to
`~/Downloads/TONE3000-win-<YYYYMMDD-HHMMSS>/TONE3000.exe` (**run-timestamp only**
— never descriptive suffixes). On this standalone box there is no `/mnt/c`, so the
script's Windows-Downloads glob finds nothing and it falls back to
`$HOME/Downloads` — correct here (the WSL `T3K_STAGE_DIR` pin in
`docs/agents/windows-build.md` does **not** apply). Signing is off by default
(set `T3K_SIGN=1` only when asked). This is a full cross-compile (several minutes)
— run it in the background.

## Host via LAN

This box is a standalone machine the user reaches over the LAN, so the download
URL is `http://kubuntu-desk.local:<port>/TONE3000.exe` (LAN IP `192.168.50.114`)
— **never** `localhost`. Serve the specific staging dir, **bounded** so it
self-terminates (don't leave an unbounded server):

```bash
timeout 3600 python3 -m http.server 8765 --bind 0.0.0.0 --directory ~/Downloads/TONE3000-win-<TS>
```

- `--bind 0.0.0.0` is required for LAN reachability; run it in the background.
- Reap stale `http.server`s first (prior runs leave 1h-bounded servers behind);
  bracket the `.` in the pkill pattern so the kill's own command line doesn't
  self-match.
- Confirm reachability server-side: `curl -sI http://127.0.0.1:8765/TONE3000.exe`
  → `200 OK` + a `Content-Length` (~38 MB).
- **Display convention:** hand the user the LAN URL inside a fenced markdown code
  block so the pi-web UI renders a copy button; keep the md5 / staged-path notes
  as normal text outside the box.

## Wine smoke test (launch-only)

Launches the exe on the headless display with `wine64` under `Xvfb`/`xvfb-run`
(this box has no GUI to leak onto — it's standalone):

```bash
WINEPREFIX=/tmp/wine-test WINEDEBUG=-all xvfb-run -a wine64 \
  build-win/plugin/TONE3000_artefacts/Release/Standalone/TONE3000.exe
```

**exit 124 = success** (the app kept running and had to be SIGKILLed). An
`ALSA … /dev/snd/seq … No such file` line is expected (no audio device) and
graceful. Caveat: Wine has **no real ASIO driver** — this proves launch, not the
ASIO dropdown entry; only real Windows verifies the combo.
