---
name: generate-windows-build
description: "Build the Windows standalone TONE3000.exe via the repo's script/win-standalone.sh helper and host it over the LAN so the user's Windows machine can download it. Run atomically: reconfigure if sources changed, build + stage, verify, then serve the staging dir over HTTP and hand the user a kubuntu-desk.local URL. No parameter."
---

# Generate Windows build + host via LAN

Produce a fresh standalone Windows `TONE3000.exe` from the **current repo**
(detect the root with `git rev-parse --show-toplevel`; work from it) and serve it
over the LAN. One invocation does the full sequence: **reconfigure → build+stage →
verify → host**, and ends by giving the user a download URL.

This box is a **standalone Linux machine, NOT WSL**. The user works from a
**Windows machine over the LAN**, so they reach the file at
`http://kubuntu-desk.local:<port>/...` (LAN IP `192.168.50.114`) — **never**
`localhost`. There is no `/mnt/c/...` here.

## Preconditions

- **Helper script:** `script/win-standalone.sh` exists at the repo root. It is the
  single source of truth for build + staging — always use it, don't hand-roll the
  cmake/staging steps.
- **Build tree:** `build-win/` is pre-configured (`CMAKE_SYSTEM_NAME=Windows`,
  MinGW cross). Confirm: `ls build-win/CMakeCache.txt`.
- **Toolchain:** `x86_64-w64-mingw32-g++` on `PATH` (this box uses the system
  MinGW at `/usr/bin/`; the `~/.pi` doc references a `buildkit` toolchain on a
  *different* box — ignore those paths here). Confirm:
  `which x86_64-w64-mingw32-g++`.

## Step 1 — Reconfigure if sources changed (the gotcha)

A plain build does **NOT** pick up new/removed source files — the source list in
`plugin/CMakeLists.txt` is evaluated at configure time. If you added or removed a
`.cpp`/`.h` (e.g. a new effect), reconfigure first (fast, reuses the cached
toolchain — no re-download):

```bash
cmake -S . -B build-win        # reuses cached generator/compiler; re-scans sources
```

Skip this only when you changed *contents* of existing files (a plain build picks
those up). When in doubt, run it — it's cheap.

## Step 2 — Build + stage (the helper script)

```bash
bash script/win-standalone.sh
```

- It loads `.env`, builds `TONE3000_Standalone` in `build-win`, and stages the exe
  to `~/Downloads/TONE3000-win-<YYYYMMDD-HHMMSS>/TONE3000.exe` (**run-timestamp
  only — never descriptive suffixes**).
- **This box:** `.env` has no `T3K_STAGE_DIR`, and there's no `/mnt/c`, so the
  script's `ls -d /mnt/c/Users/*/Downloads` glob finds nothing and it falls back to
  `$HOME/Downloads` = `/home/jamborinski/Downloads`. That's correct here — the
  WSL `T3K_STAGE_DIR` gotcha in `docs/agents/windows-build.md` does NOT apply.
- **Signing is off by default.** Only set `T3K_SIGN=1` if the user asks for a
  signed build. Leave it off otherwise.
- This is a full cross-compile (several minutes). **Run it in the background**
  (`bg_run` / `MonitorCreate`) — do not block the turn polling for it.

Capture the exact staged path + timestamp from the script's final
`=== staged (run <TS>) ===` line.

## Step 3 — Verify the staged exe

The exe must be self-contained (static MinGW runtime):

```bash
EXE=~/Downloads/TONE3000-win-<TS>/TONE3000.exe
file "$EXE"                                  # → "PE32+ … x86-64"
objdump -x "$EXE" | grep 'DLL Name'          # only Windows API DLLs (no libstdc++/libgcc/libwinpthread)
strings "$EXE" | grep -ic ASIO               # >0 proves the ASIO device type is compiled in
strings "$EXE" | grep -ic <a-string-from-your-new-code>   # >0 confirms YOUR change is linked in
```

ASIO is a HARD user requirement — if it's missing, the build is broken; fix the
build, don't ship it. The last `strings` grep is the fast proof that whatever you
just built (e.g. a new effect's `ocean*` / `spring*` identifiers) actually made it
into the binary before you hand the user a download.

## Step 4 — Host via LAN

**Reap stale servers first.** This skill leaves 1h-bounded servers behind, so a
repeat run (or an older run on a different port) may still be up and clutter the
LAN. Find them:

```bash
pgrep -af 'http[.]server'
```

Caution: that `pgrep` ALSO matches the shell command running it (its own command
line contains the string) — eyeball the PIDs and only kill the real `python3`
servers that are serving a TONE3000 share / your port:

```bash
pkill -f 'http[.]server $PORT'   # bracket the '.' so the kill's own command line
                                 #  doesn't self-match and SIGTERM the whole chain
```

Then serve the specific staging dir, **bounded** so it self-terminates (auto-prune
rule — don't leave an unbounded server running):

```bash
PORT=8765   # pick a free port; confirm free first: ss -ltnp | grep :$PORT
timeout 3600 python3 -m http.server $PORT --bind 0.0.0.0 --directory ~/Downloads/TONE3000-win-<TS>
```

- **Run it in the background** (`bg_run` / `MonitorCreate`), NOT foreground. The
  `timeout 3600` wrapper makes it die after an hour on its own; to stop it early,
  `pkill -f 'http[.]server $PORT'`.
- `--bind 0.0.0.0` is required for LAN reachability (the loopback-only default is
  not reachable from the Windows machine).
- Hand the user the URL **inside a fenced markdown code block** (\`\`\` ... \`\`\`)
  so the pi-web UI renders a **copy button** — the user copies it from the box.
  The URL is `http://kubuntu-desk.local:$PORT/TONE3000.exe`
  (or `http://192.168.50.114:$PORT/TONE3000.exe`). Keep the md5 / staged-path
  notes as normal text *outside* the box (user preference, m01000).
- Confirm reachability from the server side before reporting:
  `curl -sI http://127.0.0.1:$PORT/TONE3000.exe | head -3` → expect `200 OK` +
  a `Content-Length` (~38 MB).
- Report: the LAN URL, the staged path, and the exe md5 (`md5sum "$EXE"`) so the
  user can confirm a clean download.

## Notes / gotchas

- **Eigen `-Wzero-as-null-pointer-constant` warnings are NON-FATAL noise.** If the
  build fails, grep the log for the FIRST `error:` line — don't chase the warning
  cluster.
- **MinGW libstdc++ has no `std::tanhf`/`std::floorf`** — a Windows-only
  `no matching function for 'tanhf'` build error means use `std::tanh(x)`/
  `std::floor(x)` with float args.
- **Two configure-time patches in the root `CMakeLists.txt`**
  (`T3K_MINGW_ASIO_SEH`, `T3K_MINGW_DWRITE_CRP`) are required for ASIO +
  DirectWrite on MinGW — never delete them.
- A plain build also won't pick up a changed `.env` publishable key — that needs a
  reconfigure too (Step 1).
- Don't touch the older descriptive-named folders in `~/Downloads` — they're
  historical A/B references. Only the run-timestamped `TONE3000-win-<TS>/` is the
  fresh artifact.
- **Closeout coupling:** per the repo's closeout rule, a shipped ticket ends by
  staging a fresh standalone exe this way (DspTests + selftest + goldens green,
  commit in), recording the staging dir + md5 in the ticket log.
