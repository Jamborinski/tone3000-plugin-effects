---
type: "Reference"
title: "Windows release build"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-d44494ef3e497fea81240ef8
    resource: repo://CMakeLists.txt
  - id: openwiki-source-68a91a86c1b2c90f34fc15a2
    resource: repo://dist-win/.http8799.pid
  - id: openwiki-source-2e86156505dd09c0183e033d
    resource: repo://script/win-standalone.sh
---

# Windows release build

MinGW cross-build of the standalone Windows exe, staged and delivered over
the LAN. The whole flow is codified in the
`generate-windows-build-and-host-via-lan` skill
(`.agents/skills/generate-windows-build/SKILL.md`); the build itself is
`script/win-standalone.sh`.

## The build

- Cross-compiles with MinGW via the root CMakeLists. Two MinGW patches and
  the ccache hook there are **load-bearing**: `T3K_MINGW_ASIO_SEH` (ASLR/SEH
  fix), `T3K_MINGW_DWRITE_CRP` (DirectWrite CRP fix), and `T3K_USE_CCACHE`
  (default ON; ccache as compiler launcher).
- The script hardcodes `--parallel $(nproc)` — on a 32-core box that
  violates the machine's `-j12` cap. Run it under `taskset -c 0-11` and
  wrap with `timeout`. Incremental rebuilds for small TU changes land at
  ~18 s; full builds are much longer.
- The exe ships **unsigned** (`T3K_SIGN` off) — Windows SmartScreen will
  warn; that is expected. Signing variables (`T3K_SIGN*`) live in
  `.env.example` with machine-local keys.

## Staging

Output stages into `dist-win/TONE3000-win-<timestamp>/`. **Preserve
`dist-win/earcheck/`** (the gallery WAVs/PNGs) during any build work — the
script may clean `dist-win/`, so back it up and restore if needed.

## LAN delivery

A detached `python http.server` on **port 8799** serves `dist-win/`; the pid
file is `dist-win/.http8799.pid`. Hard rules:

- **NEVER kill or restart the listener** — new build dirs are served
  automatically the moment they appear.
- The user downloads from a Windows machine over the LAN, so the URL is
  `http://kubuntu-desk.local:8799/<tag>/TONE3000.exe` (or the IP
  `192.168.50.114`) — **never** `localhost`.
- Delivery report = build tag + exe URL + md5 + size + a `curl` 200 proof,
  with listener and gallery status confirmed untouched.

## Verify after building

`file` the exe (PE32+ x86-64), md5sum the artifact, curl the hosted URL for
a 200, and confirm the pid in `dist-win/.http8799.pid` still matches the
running listener.
