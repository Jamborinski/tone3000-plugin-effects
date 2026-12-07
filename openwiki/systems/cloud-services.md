---
type: "Reference"
title: "Cloud services & config"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-5f5b95b3d6a215fa02ceb945
    resource: repo://.env.example
  - id: openwiki-source-54aa3f4134fa6c214762f246
    resource: repo://docs/agents/windows-build.md
  - id: openwiki-source-e592877ce1adba0c2539910f
    resource: repo://plugin/ui/NativeUi.cmake
  - id: openwiki-source-2e86156505dd09c0183e033d
    resource: repo://script/win-standalone.sh
---

# Cloud services & config

Build-time and run-time configuration for the TONE3000 cloud surface
(sign-in, API origin, update notices) and the Windows staging/signing
toolchain. The template is `.env.example` at the repo root.

## Config layering and bake-in

- Layering: a variable set in the environment (CMake configure / script
  run) overrides **all** of; `.env.local` overrides `.env`; `.env` is
  gitignored.
- The cloud block (`T3K_PUBLISHABLE_KEY`, `T3K_API_DOMAIN`,
  `T3K_UPDATE_NOTICE`) is read by CMake **at configure time** into the
  generated `T3kConfig.h` (`T3kConfig.h.in`, wired by
  `plugin/ui/NativeUi.cmake`) — **a change to `.env` requires a
  reconfigure** to take effect.
- The Windows staging/signing block (`T3K_TOOLCHAIN`, `T3K_STAGE_DIR`,
  `T3K_SIGN*`) is read at **run time** by `script/win-standalone.sh` only —
  never by CMake.

## T3K_PUBLISHABLE_KEY (required)

The OAuth **client_id** the plugin uses to sign the user in; without it,
sign-in surfaces an error. The value shipped in `.env.example` is the
community key, for source builds and distro packages. It is a client ID,
not a secret, so it is fine to ship in a binary; official releases use
their own key, and users can make one at
`tone3000.com > Settings > API Keys`. Sign-in completes through a loopback
redirect (`http://localhost:<port>/`), which is auto-allowed for
publishable keys — nothing else needs registering.

## T3K_API_DOMAIN (optional)

The API origin, no trailing slash. Defaults to production
(`https://www.tone3000.com`); set it to point at a staging deployment or a
local server.

## T3K_UPDATE_NOTICE (optional, default off)

When `"true"`, the plugin fetches `${T3K_API_DOMAIN}/api/v1/plugin/version`
**once on startup** and shows an "update available" notice if that version
is newer than the running build. Off by default (forks).

## Windows staging & signing vars

Read by `script/win-standalone.sh` only:

- `T3K_TOOLCHAIN` — staged buildkit dir (GCC/CMake/libraries; default
  `$HOME/buildkit`). The script prepends
  `$T3K_TOOLCHAIN/{cmake-*/bin,hostbin,stage/usr/bin}` to PATH and exports
  `LD_LIBRARY_PATH` for its `stage/usr/lib` when present; otherwise system
  cmake/gcc are used.
- `T3K_STAGE_DIR` — where `TONE3000-win-YYYYMMDD-HHMMSS/` dirs are created
  (default: first `/mnt/c/Users/*/Downloads` (WSL), else
  `$HOME/Downloads`).
- Authenticode signing — **off unless `T3K_SIGN=1`**. Certs/keys live
  OUTSIDE the repo (`T3K_SIGNING_DIR`, default `$HOME/signing`) and are
  never committed; setup in the signing dir's README and
  `docs/agents/windows-build.md`. Supporting vars: `T3K_SIGN_CERT` (p12
  basename, no path/suffix), `T3K_SIGN_PASS` (blank for passwordless p12s),
  `T3K_SIGN_TS` (RFC3161 timestamp URL, default
  `http://timestamp.sectigo.com`), `T3K_SIGN_VERIFY` (post-sign chain
  check, default 1). Local trust-chain tests:
  `script/signing/build-minica.sh` (mini-CA, no-password p12) and
  `script/signing/make-demo-cert.sh` (plain self-signed demo).
