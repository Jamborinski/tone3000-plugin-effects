# TONE3000 Plugin — AGENTS.md (INDEX)

For AI agents (pi, Cline) working in this repo. **This file is the always-loaded
index — task-specific rules live in `docs/agents/`, and the persistent
architecture/overview of the repo lives in `openwiki/`.** Each sub-file carries the
genuine rule detail; the danger summaries below are the safety net, not a substitute.

## OpenWiki — the persistent reference
`openwiki/` is a generated, evidence-backed architecture index of the repo
(every page's claims cite the files and line ranges that back them). It is the
preferred starting point when you need to *understand* a subsystem — read it
before opening source, to save round-trips and to surface the load-bearing
invariants (the CONSIDERED & DECLINED items, the per-mode laws, the four
state places, the 256-sample convolver cap, etc.) as a coherent page before you
even know which file to open. It is **descriptive**, not prescriptive — the
`docs/agents/*` files above remain the load-bearing RULES. Open
[`openwiki/quickstart.md`](openwiki/quickstart.md) for the entry point, then
follow the links into:

- **[`openwiki/architecture/audio-path.md`](openwiki/architecture/audio-path.md)** — 48 k chain domain, lanes, block types,
  256-sample convolver cap, worker pool, zero-latency contract.
- **[`openwiki/systems/nam-engine.md`](openwiki/systems/nam-engine.md)** — phase interleave identity, voices,
  multi-core, A2 gate, clean-room rule.
- **[`openwiki/systems/ir-convolution.md`](openwiki/systems/ir-convolution.md)** — `BudgetConvolver` vs JUCE OLA, the 256-sample
  block cap, amplitude law, ConvolutionReverb.
- **[`openwiki/systems/effects-invariants.md`](openwiki/systems/effects-invariants.md)** — all 6 reverb modes, plate (DAT engine, mode 0) + legacy comb-plate (Digital PLT arm), CONSIDERED
  & DECLINED, mode/subtype (type) rule.
- **[`openwiki/systems/param-chain-wiring.md`](openwiki/systems/param-chain-wiring.md)** — KnobScale storage split, four state places block, MidiMapper target kinds.
- **[`openwiki/systems/presets-persistence.md`](openwiki/systems/presets-persistence.md)** — T3KB/T3KH, PresetManager 3-tier, ChainHistory, UiPrefs.
- **[`openwiki/systems/cloud-services.md`](openwiki/systems/cloud-services.md)** — OAuth triple sign-in paths, token rotation, ConnectionGate.
- **[`openwiki/systems/ui/`](openwiki/systems/ui/page.md)** — design space, Services, view tree, testbed modes.
- **[`openwiki/build-and-ops/dsp-test-suite.md`](openwiki/build-and-ops/dsp-test-suite.md)** — test-dsp.sh loop, the gtest silent-0 trap, the real-source-compile rule, fixtures.
- **[`openwiki/build-and-ops/windows-release.md`](openwiki/build-and-ops/windows-release.md)** — MinGW cross-build, ASIO, the two `T3K_MINGW_*` patches, staging.

Retrieval: local `openwiki` v0.7.2 (pi tools `openwiki_begin` / `submit_plan`
/ `next_page` / `submit_page` / `finish`); see the note below the hard-rules
section. Source code and tests remain authoritative over the wiki; a wiki
statement is a claim to be verified, not a fact to be believed.

- **IF `openwiki/` EXISTS (committed pages on disk), NEVER RUN `openwiki_begin(mode="init")` — ALWAYS `mode="update"`.** init wipes and rebuilds from scratch (it only keeps pages in its plan, deletes all others). `update` reconciles claims + sources/verified per page and preserves existing pages. For NEW pages: hand-write the `.md` prose, submit claims via the update plan, commit with the rest. If a stale run blocks you: read `openwiki/.run.json` ONCE, then act — never loop `begin`. **Recovery from an accidental init:** `git checkout HEAD -- openwiki/` restores all committed pages; new untracked pages survive the restore. (User call 2026-10-15: init destroyed 16 pages twice.)

## Protocol (mandatory, not a suggestion)
1. **Match by PATH, not by vibes, before you edit anything:**
   - touch `plugin/include/effects/{delay,chorus,tremolo,compressor}/**|plugin/src/effects/*` or `test/src/*` → **`docs/agents/dsp-invariants.md`** — and **`docs/agents/audio-testing.md`** (the sonic measurement protocol: click-index/jump metrics, comb & dropout laws, per-effect probe matrix, the hunt→measure→guard loop)
   - reverb-mode tuning against an **IR reference** (retune a mode in `plugin/include/effects/reverb/Reverb.h`, add a reference-IR test / comb·decay metric / plate-vs-conv A/B) → **`docs/agents/ir-reverb-training.md`** — and `docs/agents/audio-testing.md` (block-size sweep is the fastest click diagnostic)
   - touch `plugin/ui/**`, chain state, KnobScale, tiles, a param's plumbing → **`docs/agents/ui-wiring.md`**
   - touch `plugin/ui/testbed/**`, TileShot/Compare, UI goldens, or re-shooting a tile → **`docs/agents/ui-snapshots.md`**
   - touch `CMakeLists*`, `build/`|`build-win/`, `script/win-*`, or a Windows exe → **`docs/agents/windows-build.md`** (and `linux-build-deep.md` if it's the Linux build/fresh-configure/helper)
   - `git merge`/`fetch upstream`, tags/branches/push → **`docs/agents/merge-upstream.md`**
   - borderline (a param change that affects both DSP and wiring, a build that touches UI, …) → **read every matching file; default to `dsp-invariants.md` + `ui-wiring.md`.**
2. **Open the file BEFORE writing** to the area it covers. Cross-references are
   also at the bottom of each sub-file.
3. **Declare it in your reply:** "opened `docs/agents/…  before editing
   `<paths>` " (or "no sub-rule matched — pure X").
4. If you discover you were in a covered area without having read its file →
   stop, read it, then continue (even if you already started, re-check the file
   against what you've written).

## What this is
A JUCE **9.0.3** audio plugin (VST3 / AU / CLAP / LV2 / Standalone) that loads
**Neural Amp Modeler (NAM)** captures and **impulse responses (IRs)**, plus the
effects suite (Delay/Chorus/Tremolo/Compressor/Reverb). C++20, CMake (Ninja).
NAM + AudioDSPTools are in-tree (`plugin/NeuralAmpModelerCore`,
`plugin/AudioDSPTools`) — `Dependencies/` trees are hand-populated, load-bearing.
DSP tests: GoogleTest (fetched to `libs/googletest`).

## Build & test (used in almost every task)
Repo: `/home/jambo/dev/tone3000-plugin-main` · WSL Ubuntu 26.04 · staged
toolchain under `/home/jambo/buildkit/stage/` (GCC-16, CMake 4.2.3).

```bash
# canonical env (any manual cmake/ninja step) — see linux-build-deep.md for full recipes
export PATH=/home/jambo/buildkit/cmake-4.2.3-linux-x86_64/bin:/home/jambo/buildkit/hostbin:/home/jambo/buildkit/stage/usr/bin:$PATH
export LD_LIBRARY_PATH=/home/jambo/buildkit/stage/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}

# DSP tests (the fast loop)
./script/test-dsp.sh                  # configure-if-needed -> build -> run
./script/test-dsp.sh 'DelayTest.*'    # gtest filter
# or direct:
LD_LIBRARY_PATH=<stage lib dir> ./build/test/DspTests_artefacts/Release/DspTests
```
- **Fresh shells start empty** — every `MonitorCreate`/delegate background job and even some
  foreground tool calls start with a **minimal env**: `cmake: command not
  found`, missing stage libs. Export the two canonical lines (`PATH` +
  `LD_LIBRARY_PATH`) at the top of EVERY build/test command.
- The suite **grows with features** (604 as of the 2026-10-21 wave/volume + crash-fix closeout d0045a7; 560 the 2026-10-20 state-size closeout; 503 the 2026-10-16 reverb-budget pass) — **never assert a
  stale total** on failure; check build RC and that the test names actually ran.
- **gtest silent-0 trap:** a comma list like `--gtest_filter='A*,B*'` can run
  **0 tests with exit 0** (a green lie); a single `A*` works. Always confirm the
  "Running N tests" line is non-zero before trusting the run.
- **The suite has a UI exception** — `DspTests` compiles the real DSP and
  exactly one UI file (`plugin/ui/core/Labels.cpp`, the KnobScale readout
  formatter for the scale-contract tests); everything else in `plugin/ui`
  (views, widgets, services) is excluded. A green DspTests does NOT prove the
  UI links — verify UI changes with a GUI build
  (`cmake --build build --target TONE3000_Standalone` or `_VST3`) or the
  testbed (`script/test-ui.sh` — runs `UiTestbed --selftest` on an isolated
  X display via xvfb-run, so the focus-policy tests exercise real keyboard
  focus WITHOUT stealing your input on the live display) before committing.
  (See [`openwiki/build-and-ops/dsp-test-suite.md`](openwiki/build-and-ops/dsp-test-suite.md).)
  A **juce-end-to-end** supplement (2026-10-18, `f0b06d4`) adds real-pointer
  drags: `xvfb-run -a node plugin/ui/testbed/e2e/node-drag.js` (35 check()
  asserts; `T3K_E2E_APP` env overrides the app binary);
  it is an ADDITION to the testbed gates, not a replacement (spec
  spc-1792273651114-39383).
- **9p mtime + stale `.o`:** after a Windows-side edit of a WSL repo file, `touch` it before
  building (`no work to do` otherwise); if an edit didn't recompile, `rm -f` the exact `.o` and
  rebuild — per tree: DspTests `build/test/CMakeFiles/DspTests.dir/src/<t>.cpp.o`; UiTestbed
  `build*/CMakeFiles/UiTestbed.dir/NodeViewE2E.cpp.o` is FLAT, `.../UiTestbed.dir/home/jambo/dev/tone3000-plugin-main/plugin/ui/views/nodeview/NodeView.cpp.o` is NESTED — always confirm the `Building CXX` line in the build output before trusting the run.
- Windows exe (already configured): `cmake --build build-win --target
  TONE3000_Standalone` — staging/recipes/details: `docs/agents/windows-build.md`.

## Read before doing (the pointer index)
| If you're about to… | Read first | The one line that matters |
|---|---|---|
| Build / stage a **Windows `.exe`**, change `.env` key, Wine-test | `docs/agents/windows-build.md` | Stage = `script/win-standalone.sh` → `TONE3000-win-YYYYMMDD-HHMMSS` (run-timestamp only); ASIO is a hard requirement; keep the 2 `T3K_MINGW_*` patches |
| **Merge / sync `upstream`**, or push branches/tags | `docs/agents/merge-upstream.md` | `upstream`=tone-3000, `origin`=fork; resolve per-function; DspTests + Win link BEFORE committing; commit only conflicted files; push only when told |
| Fresh-configure, **GUI** link, ALSA/X11/freetype errors, VST3 helper, add/remove sources | `docs/agents/linux-build-deep.md` | ALSA `-lasound` resolves via pkg-config (the shim — don't revert); `--sysroot` on the helper; never hand-edit `build.ninja` |
| Touch any **param / knob / scale / tile / chain state** | `docs/agents/ui-wiring.md` | A block field needs all FOUR state places; 0..1-stored human-unit knobs MUST declare `toStored`; new 5-knob kinds need `numParams_` |
| Change any **DSP engine** (Delay/Chorus/Tremolo/Compressor/Reverb) | `docs/agents/dsp-invariants.md` | Per-mode laws + CONSIDERED & DECLINED items are contracts; shared Mod = **wet-unity + added chorus layer, never a crossfade law**; **τ (one-pole smoothing) belongs on an ADDED wet path only — never in a feedback-loop feed** (2026-10-17: the in-loop τ killed the wet in the user's A/B); stage CPU ceiling (reverb, pinned 2026-10-16): **23 us/block@128** per mode (house convolver @ 5–6 s stereo IR, avg 22.94 us measured); spring **46 us** (2x); measured max-spike cap ~410 us — zero-latency unchanged; **waived for the DAT plate (user m00552)**; delay design at `research/delay-modes.md` |
| **Train a reverb mode against a convolved IR reference** (Plate now; Spring/Digital/Chamber next) — retune `Reverb.h`, add a reference-IR test, comb/decay metric, plate-vs-conv A/B or CPU bench | `docs/agents/ir-reverb-training.md` | Convolve the reference with the **house** `BudgetConvolver`; **peak-normalise both sides**; **measure the reference's own numbers first** — the guard must pass for the reference (the plate reference itself drifts +4.85 dB) |

## Hard rules (always apply, no file needed)
- **The NODE VIEW (strip view) is the PRIMARY UI. The gallery is SECONDARY**
  (user m04350). Every UI feature ships on the node strip first / as the
  acceptance surface — verify the strip (e2e/selftest shots) before declaring
  any UI spec met; the gallery tile gets verified too, but a tile-only pass
  is NOT enough. User screenshots are the acceptance view — check which
  view they show.
- C++20, match the existing style; keep changes scoped to the ticket; no
  drive-by refactors.
- Tests live in `test/src/` and compile the **real** plugin sources (not
  copies); `libs/googletest` is in-tree.
- Don't commit scratch/review notes (benchmark reports, QA checklists, draft
  tickets) unless explicitly asked.
- **Zero-latency decision (2026-10-06, keep):** **ZERO latency** (causal flux
  integrator OK; the NAB pair are exact inverses; NO oversampling) applies
  to ALL ports and DSP work; the desktop build's optical-compressor port is
  unusable — never pull from it.
- **Model/subtype (type) tuning is permissive (CAN, not MUST) — 2026-10-13:** a mode + model (e.g. the legacy reverb comb-plate — the former Plate/"140" law, **now the Digital PLT arm, mode 5 / type[5]==2, since T-DAT-001 moved Plate to the DAT engine** — `Params::type[mode]` axis, `numTypes()`/`defaultDialsForType()`) may carry its own neutral defaults (50 % dials; decay 2.0 s = reference length) + reference-IR law (LONGER = DARKER, the direction the plate reference family itself measures) — it must keep the generic/shared mechanism and the other modes separate (other modes stay bit-identical). The rule is GENERAL (any effect mode/subtype); full text + the plate/"140" instance + the biquad landmine: `docs/agents/ir-reverb-training.md`; one-liners: `dsp-invariants.md` § Reverb + `ui-wiring.md`.
- **Always MEASURE DSP changes sonically, not just algebraically — STANDING
  RULE for every effect (DSP engine, modulation, any audio-stage work)**
  (lesson 2026-10-15: the Reverb Mod took 13 ear-cuts because every prior gate
  was level-law math + CPU — "subtle", "clicking", "wrong colour" are
  measurement GAPS, not taste):
  render the REAL engine with the knob off/on, white noise + a 440 Hz tone,
  and report numbers for: added-layer level vs the wet (dB), layer spectral
  tilt (Hz centroid of `on - off`), L-vs-R independence/correlation, and a
  sharpness/click metric (derivative RMS, transient hunt). Pin the useful
  ones as tests. Full protocol (stimuli, deciding metrics per artifact class,
  probe matrix, diagnostic tree): `docs/agents/audio-testing.md`.
- **New-effect acceptance checklist — MANDATORY before declaring a new
  effect done** (user rule 2026-11-28, Studio Compressor): every item that
  applies must have concrete evidence (screenshots + numbers), not "it
  compiles":
  - **Screenshots in the app**: the effect on the NODE STRIP and its gallery
    tile (TileShot / UiTestbed under Xvfb).
  - **Drive every knob in-app** (chain `setBlockParam`, param 0 vs 1, same
    signal): report a live/inert table per mode. A param may be inert in a
    mode only if the engine has no such control there — say which.
  - **Modes differ** (only if the effect has modes): render the same signal
    in every mode, pairwise max-diff matrix — every off-diagonal > 1e-4.
    Two identical modes = bug.
  - **Add-menu present**: the effect is in the node-block "Add" menu
    (AddTile) and node palette (NodeModel) — show the menu screenshot.
  - **Mode persistence** (only if the effect has modes): a selected mode +
    non-default params survive close→reopen through the REAL autosave path
    (serialize to state → restore into a fresh processor → mode/params
    match and the render matches that mode). Default block restores to
    mode 0.
- **Multi-mode effects: level-match the modes at defaults** (learned
  2026-11-28, Studio Compressor — raw spread was 35.6 dB: OPTO clipping at
  +2.65 dBFS, FET BLACK −23.8 dB under). Before shipping, render one fixed
  reference (sine + pluck train) through every mode at default params,
  measure RMS/peak per mode, and apply a per-mode trim table in the WRAPPER
  (post-engine, pre-user-gain, smoothed on mode switch, engine DSP
  untouched). Pin it with a level test asserting post-trim RMS within ±3 dB
  of the mean (StudioCompLevelTest is the template).
- **Windows cross-build gate for engine code** (learned 2026-11-28):
  MinGW defines EMPTY `near`/`far` preprocessor macros (windows.h/malloc.h
  via JUCE), so C++ identifiers named `near`/`far` compile on Linux and break
  the Windows build (first bite: MultiCompOversampler halfbandSum params →
  nearP/farP). Linux DspTests green is NOT proof the Windows build works —
  after adding/changing engine code, run
  `T3K_STAGE_DIR=<dir> bash script/win-standalone.sh` and check it compiles.
- **JUCE 9.0.3 (fork) API traps, measured 2026-10-20:**
  - `juce::MemoryOutputStream` has NO `(void*, size_t)` default-arg trap you'd expect —
    `juce::MemoryOutputStream out(nullptr, false)` silently matches the
    0-byte fixed-buffer overload and `writeToStream` writes 0 bytes with no
    error (the state-save blob was exactly its 5-byte header). Back every
    save buffer with `juce::MemoryBlock` explicitly.
  - `juce::ValueTree` lives in `juce_data_structures` (`modules/juce_data_structures/values/`),
    NOT juce_core; `juce::Component` has no `getClassName()` (tag with a
    `dynamic_cast` type-check lambda); `juce::Viewport` has no public
    `getVisibleArea()`; `juce::String::contains` takes a single
    `StringRef` (no case-sensitivity overload).
  - `juce::MemoryBlock` has no `std::vector` ctor —
    `juce::MemoryBlock(vec.data(), (int)vec.size())`.
  - A standalone scratch JUCE program (own g++ build of `juce_core` +
    modules) writes 0 bytes through its streams in this tree — its module
    settings are incomplete; measure inside DspTests/UiTestbed instead of
    trusting a scratch binary.
- **`edit` tool drift trap (this repo, WSL/9p):** it intermittently reports
  spurious "content drift" even when the oldText is verbatim. On failure:
  re-check with `grep -n`/`sed -n`, then apply via `python3` `str.replace`
  (`assert s.count(old)==1`) or `sed -i`, and verify with `grep -n`.
- **Research corpus lives in `research/`** (probe scripts `*.py` + data
  `*-data.txt` + reference docs `*.md`); feature/research tickets link into
  it from their References section (e.g. `research/overdrive-references.md`,
  `research/rack-reverb-references.md`). Prose docs there are hand-written
  (NOT generated); idea-level external references carry a provenance table.
  No license/clean-room tracking — reference material is simply a
  spec/measurement reference, never copied verbatim (the measure-don't-copy
  rule above covers reference-derived constants).
- **Never commit credentials.** Local-machine rules + session lessons
  (long-job patterns, GPU, build env): the global pi AGENTS.md at
  `C:\\Users\\jambo\\.pi\\agent\\AGENTS.md` (WSL path
  `/mnt/c/Users/jambo/.pi/agent/AGENTS.md`); Cline →
  `C:\\Users\\jambo\\Documents\\Cline\\Rules\\global.md`. The WSL `jambo`
  sudo password lives in the global AGENTS.md Credentials section —
  use it there (local, never-committed file); never commit it, and do NOT ask the user for it.

<!-- OPENWIKI:START -->

## OpenWiki

This repository has a generated `openwiki/` evidence index. It is optional just-in-time context, not required startup reading.

- Do not enumerate, preload, or search wikis at task start. Use retrieval when the user asks for it, when unfamiliar architecture or dependency behavior materially affects the task, or when source inspection leaves an important uncertainty. Stop once the question is grounded.
- When those conditions apply and OpenWiki retrieval tools are available, use `openwiki_search` for just-in-time context and `openwiki_read` for the relevant complete sections. If search returns `workspace_required`, ask which listed workspace to use and retry with its ID.
- Use `openwiki_list_workspaces` or `openwiki_list_wikis` when workspace membership itself needs to be discovered.
- If the retrieval tools are unavailable, read `openwiki/quickstart.md` and follow its links to the relevant pages.
- Treat source code and tests as authoritative. A brief's unknowns and review items are verification gaps, not automatic requirements.
- Prefer the narrowest quiet validation that proves the changed behavior. Preserve complete failure output.

Use the repository's documented maintenance process to refresh generated pages after source changes. Check its configuration and completed runs before relying on automatic updates. Do not hand-edit generated OpenWiki pages unless explicitly asked; prefer updating source code/docs and letting OpenWiki regenerate.

<!-- OPENWIKI:END -->

## On ticket completion (docs/tickets close-out)
- **STAGE A WINDOWS EXE — user-mandated, every closeout:** after DspTests /
  selftest / goldens are green and the commit is in, run
  `bash script/win-standalone.sh` (background it if > 3 min) and record the
  staging dir (`TONE3000-win-YYYYMMDD-HHMMSS`) + md5 in the ticket log. Don't
  close a shipped ticket without it (detail: `docs/agents/windows-build.md`).
- **When closing a ticket in `docs/tickets/` (or a session that landed
  user-visible behavior / API / param / mode changes), RUN the OpenWiki
  UPDATE — `openwiki_begin(root, mode="update")` → plan per the changed
  pages (or `pages: []` if no page needs edits — but never delete
  `openwiki/quickstart.md`) → process the page jobs → `openwiki_finish` —
  so the `openwiki/` evidence index reflects what just shipped.
  When in doubt which pages need rewriting, the page job's `seedPaths` +
  `instructions` are the ground truth.
  **Caveat (global AGENTS.md, verified 2026-10-15):** update mode only
  reconciles claims + the page's `sources:`/`verified.at` — it does NOT
  refresh the human-facing `.md` prose. If new facts need to be visible in
  the page text (a new law/constant/section), hand-edit the page `.md` and
  commit it with the claims.

## Code style conventions
- **Naming:** classes PascalCase (`Chorus`, `StudioReverb`); methods/members camelCase (`setParams`, `params_`); constants `k`+PascalCase (`kMaxDelaySlew`, `kBaseMs`); files PascalCase matching class (`Chorus.h`).
- **Formatting:** 2-space indent; K&R braces (same-line for methods, next-line for classes); pointer/ref style `type& name` / `type* name` (no space before &/*); ~100-col soft limit.
- **Includes:** `#pragma once` → JUCE modules `<juce_*/juce_*.h>` → `<std>` → project `"X.h"` (see plugin/include/effects/chorus/Chorus.h:1-7).
- **Errors:** `DBG()` for diagnostics; early-return with safe defaults; no exceptions in audio path; `assert` only for invariants that cannot fail at runtime.
- **Commits:** `Component: imperative description` (e.g. `Tape Echo: three-head tape delay…`); no conventional-commit prefixes.
