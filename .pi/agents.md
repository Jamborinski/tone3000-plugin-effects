# Custom Agent Rules

See .pi/lessons.md for timestamped gotchas & lessons learned; read the matching entry before hitting a known trap again.

## Windows build
- **"windows build" means use the Windows helper script: `bash script/win-standalone.sh`.** Do NOT hand-configure the cross-compile by hand — the script is the source of truth. It builds `TONE3000_Standalone` (the self-contained `.exe`) and stages it to `$T3K_STAGE_DIR` (default: WSL `/mnt/c/Users/*/Downloads`, else `~/Downloads`).
- **Fast test-build loop (once `build-win` is already configured):** rebuild the exe WITHOUT re-configuring via `cmake --build build-win --target TONE3000_Standalone --parallel 12` (never bare `-j` on this box). `win-standalone.sh` is the from-scratch configure+build+stage path; once the tree exists, `cmake --build` is the fast loop.
- The script prepends a **staged buildkit** (`$T3K_TOOLCHAIN`, default `~/buildkit`) to `PATH` — its own CMake + MinGW. If the buildkit is absent it falls back to system cmake/gcc. A system **CMake 4.x** ignores `-DCMAKE_SYSTEM_NAME` on the command line (the old repo convention), so a from-scratch configure needs a toolchain file (`cmake/windows-mingw-toolchain.cmake`); the buildkit's CMake 3.x does not. If the buildkit is missing and you must configure by hand, use: `cmake -DCMAKE_TOOLCHAIN_FILE=cmake/windows-mingw-toolchain.cmake -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -B build-win .`
- The **Standalone `.exe` does not need `vst3_helper`** (that tool is VST3-only, for the Content.json manifest). On MinGW the vst3_helper fails to link (`undefined reference to __imp_CoCreateGuid` — needs `-luuid -lole32`); build the Standalone to avoid it. To also build the VST3, the vst3_helper CMakeLists (`libs/juce/extras/Build/CMake/juce_vst3_helper/CMakeLists.txt`) needs the MinGW `-luuid -lole32` block (it is CRLF-managed by `script/mingw-patch.py`, so patch it there, not by hand-editing).
- Do NOT embed CMake `if`/`endif` inside `[=[ ]=]` escaped-bracket string patches in the root CMakeLists.txt — CMake 4.x mis-parses them and corrupts the rest of the file's block structure (symptom: an unrelated `FATAL_ERROR` fires even inside `if (FALSE)`, and its reported line number is wrong).
- **`bash script/win-standalone.sh` from-scratch builds (~20 min) MUST run backgrounded as a background TASK** — dispatch `T3K_STAGE_DIR=dist-win bash script/win-standalone.sh` via bg_run (isAgent:false; `setsid nohup` + log + sentinel, `nproc`→12 PATH shim), end the turn while the sentinel is pending, and run long test suites the same way — never a foreground bash call or sleep-poll loop (the harness wall-clock timeout kills a foreground build mid-compile).

## Windows exe LAN hosting (share a staged build with the user's Windows box)
- The user works from a **Windows machine over the LAN** — a dev/exe server here is reached via `http://kubuntu-desk.local:<port>` (or the LAN IP `192.168.50.114`), **NEVER `localhost`**. Hand the user the `kubuntu-desk.local` URL.
- To share a freshly staged exe for a bounded window, serve the stage dir with a **self-terminating** Python HTTP server — `timeout <secs>` so it dies on its own (the 2026-11-21 default was 30 min = `timeout 1800`), bound to `0.0.0.0` so the LAN can reach it:
  `timeout 1800 nohup python3 -m http.server 8765 --bind 0.0.0.0 --directory ~/Downloads/TONE3000-win-<ts> > /tmp/lan_exe_server.txt 2>&1 &`
  Then hand the user `http://kubuntu-desk.local:8765/TONE3000.exe`. Port 8765 is the convention (check `ss -tlnp | grep 8765` first). `timeout` SIGTERMs the server at the deadline — no `pkill` sweep needed; do NOT leave an unbounded `http.server` running.
- `python3 -m http.server` reports the exe as `application/x-msdos-program` (Content-type) — confirm the serve with `curl -sI` showing a `Content-Length` that MATCHES the on-disk exe byte size before handing the URL (a bare 200 can come from a stale/dead server with the wrong size; 0 bytes = the server is dead).
- **Never kill or replace an existing listener on the serve port** (e.g. a long-lived `:8799` dist-win server) — check `ss -tlnp` first and pick another port; if one must be replaced, that is an explicit user decision, never a cleanup reflex. Serve detached (`setsid nohup`) with a **pidfile** so the server can be found and stopped deliberately.
- Before reporting a build URL, `curl`-verify **200 for BOTH the directory listing AND the exact exe file** — and hand the user a **clickable markdown hyperlink** (`[TONE3000.exe](http://kubuntu-desk.local:8799/...)`), never a bare localhost URL (the user is on Windows over the LAN).

## New EffectKind wiring (the easy-to-miss places beyond the 4 chain-state ones)
- **NEW PARAM on an existing kind:** grep an EXISTING param name (e.g. `time2`, `modDepth`) to get the authoritative site list — a new param touches ~16-22 sites: RackDelay.h/cpp, ChainBlock.h (member + `params()` + the `isEffectParam` allowlist), ChainState.h/.cpp, ProcessorState.cpp (save/load), ProcessorChain.cpp (field copy/forward/setProperty/allowlist/setBlockParam), EffectParams.cpp, Help.h/.cpp, KnobScale.h, NodeView.cpp, tests. Grep is the ground truth — do not hand-remember the list.
- The 4 chain-state places (`docs/agents/ui-wiring.md`) get the param VALUES round-tripping, but a brand-new `EffectKind` has SEPARATE registration sites that, if missed, make the block "work sonically but be unselectable / show the wrong icon" (the 2026-11-21 Spring Reverb report: it was missing from the **node right-click add-menu** and showed a **plain reverb icon**).
- **Node menu + cell icon (the two that bite):** `plugin/ui/views/nodeview/NodeModel.cpp` — add a `kKindX` to the kind table AND a case in `Model::kind(effectKind)`, AND the kind string to `Model::paletteKinds()` (that last one is the node right-click add-menu; missing it = not selectable from the node menu). And `plugin/ui/core/AudioIcon.h` — add a case in `audioIconFor(EffectKind)` returning the dedicated `audio_icons::kX` art; missing it makes the node cell's primary two-tone path return nullptr and fall back to the generic `kindSvg` icon (a *different* effect's art reads as "plain/wrong").
- **Full checklist for a new EffectKind** (verify each, not just the chain-state 4): (1) ChainBlock.h enum + `effectKindToString/FromString` + per-kind fields + engine member + the `X::Params xParams()` aggregate builder; (2) Processor.cpp audio-dispatch branch; (3) the 4 chain-state places; (4) AddTile.cpp gallery add-menu entry; (5) EffectParams.cpp `paramsFor` knob table (full + compact); (6) EffectTile.cpp `numParams_` ternary + face; (7) NodeModel.cpp kind table + `Model::kind` + `paletteKinds()`; (8) AudioIcon.h `audioIconFor(EffectKind)`; (9) KnobScale.h scales; (10) Help.h/cpp keys; (11) CMake: plugin/CMakeLists.txt (sources + include dir) + test/CMakeLists.txt (test cpp + engine cpp) — AND the testbed surface: the include dir in plugin/ui/NativeUi.cmake's list + the engine .cpp in plugin/ui/testbed/CMakeLists.txt for BOTH UiTestbed and TileShot (the 2026-11-24 19:50 entry; a green main-GUI build does NOT prove the testbed builds — run `bash script/build-testbed.sh`). A new knob on an EXISTING kind still needs the `ChainRoundTrip` sweep in `test/src/effect_ui_scale_tests.cpp` (see the Testing section above).
- **Gallery titles live in ONE function: `tileTitleForKind()` (plugin/ui/views/gallery/EffectTile.h/.cpp).** Every registered effect kind must have a title entry there — it is the single source; the SelfTests pin "every registered kind names itself" catches new kinds. Never reintroduce an inline title ternary with a fallback (it silently mislabels any kind the ternary forgot).
- **Fan the new-EffectKind work out with subagents (don't do it all serially):** (a) a read-only `scout`/`reviewer` per subsystem (chain-state / gallery UI / node-view / build-systems) mapping where the reference kind (retroreverb) appears → where the new kind must appear; (b) one `worker` per build tree to make it compile + render (see the build-tree gotcha below); (c) a final read-only `reviewer` auditing every item in the checklist above BEFORE handing the user a build to eyeball. Pin the thinking level per task (e.g. `model "radiance/qwen3.8-27b-heretic:medium"`) — the worker's default `high` 400s on this box. The coupled multi-file edit itself stays one writer (the main session); only the discovery, the per-tree builds, and the completeness audit fan out.

## Param-restore funnel (chain load) — one place
- All loaded chains restore params through ONE funnel: `TONE3000Processor::applyBlockSettings` (plugin/src/ProcessorState.cpp:~950), which pushes `setParams` per effect at chain load — project load / undo / redo / preset / duplicate / paste ALL converge there. An effect (or param) missing from that funnel loads SILENTLY with factory defaults (this bit Rack Delay, and previously Delay's `dcBlock` and all of Tremolo). When wiring a new effect/param, add it to `applyBlockSettings` — the in-memory `setBlockParam` path passing does NOT prove it survives a chain load.

## Testing (do this BEFORE calling a feature done)
- **Test before shipping.** A green build + "the string is in the binary" is NOT verification. Exercise the feature: for UI, render + screenshot and drive each control to confirm the state changes; for DSP, a unit test that feeds audio and asserts the output moves when a control moves. Hand the user a build/link only after it's demonstrated working.
- **NEW KNOBS: run the knob-movement sweep BEFORE shipping.** A knob that round-trips on paper but moves finicky in the UI is a real defect. Every new knob (param + scale) MUST be added to the `ChainRoundTrip` sweep in `test/src/effect_ui_scale_tests.cpp` (see `SpringKnobsWrittenViaUiScaleSurviveResync`): for each position `{0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}`, write `knobToStored(scale, n)` via `setBlockParam` and verify (1) the stored value lands **inside the engine's `kMinX..kMaxX` clamp**, (2) `getChainState` round-trips it **unchanged**, (3) `knobFromStored(scale, back) ≈ n` (the resync knob position). A knob whose stored value escapes the clamp range -- the "changes sound then snaps back" class -- snaps to the wrong end on resync (the 2026-11-21 "finicky spring knobs" report: drive/tension/decay/width/predelay/excite/presence/ducking all snapped to min because their params were missing from the chain-state `"params"` object). **Every DSP tail/wash effect MUST also have a tail-audibility test** (an impulse produces a wash peak above an audible floor, not just finite/bounded) -- see `SpringReverbTest.TailIsAudibleAtMaxDecay`; a reverb that "works" on paper but is inaudible is a bug. **Do NOT ship a new knob/tail until its sweep passes.** Full detail: `docs/agents/ui-wiring.md` ("New-knob movement gate").
- **Use our own suite** — `plugin/ui/testbed/SelfTests.cpp`, run via `ctest --test-dir build -R UiSelfTests` (real `TONE3000Processor`). Do NOT pull in external test frameworks (e.g. juce-end-to-end).
- **Keep tests fast/optimal.** Pure-DSP tests (the amphead modules in `plugin/include/effects/amphead/`) must be math-only: construct the module, `prepare(sr)`, fill a SMALL buffer (≤2048 samples), `process()`, assert. No `LiveScenario` / message-loop pumping (that's the slow UI path, ~tens of seconds). A DFT at a few fixed Hz (`sum x[i]cos/sin(2π·f·i/sr)`) measures band gain cheaply.
- **Scope DspTests to the affected family during iteration.** The full DspTests suite takes 30+ min and can eat a subagent's 1-hour window; run the affected family only — `--gtest_filter='RackDelay*:Detune*:StripKnob*:StripGalleryParity.*:*Delay*:*TapeEcho*'` (~2-4 min) — and run the FULL suite only at milestone commits. (Since the 2026-12-05 shard wave the FULL default run is sharded: `./script/test-dsp.sh` runs ~6 parallel unit shards — suites or individual tests, per the plan in the script — ~90-105 s wall; `--jobs 1` restores the single sequential process.)
- **Bit-identical default gate (tone3000):** every new effect param's DEFAULT must be IEEE-bit-identical to the pre-change DSP path (Rack Delay: width=1.0, detune=0, taps off → +0.0f, noise endpoints exact), locked by a DspTests bit-identity test comparing two identically-seeded engine instances with `==`. A default that shifts the signal is caught immediately — this made every feature addition regress-safe.
- **Add a test** = a `struct XTests : juce::UnitTest { XTests() : juce::UnitTest("name", "ui") {} void test() override { beginTest(...); expect(...); } }` in SelfTests.cpp — the `"ui"` category is auto-run by `runSelfTests()`; no extra registration needed. Include the module headers at the top.
- **CycleToggle strip selftests must filter child walks by `isVisible()`.** The clip/supply strips ride as hidden children on the node strip; an unfiltered child count aborts the fixtures early (hidden strips were counted as missing/extra).

## NAM Amp tone stack pipeline

- **Generator is the source of truth.** `tools/gen_amp_circuits.py` +
  `tools/tonestack-models/` live in the repo. Never hand-edit the 4 TUs
  (`AmpHeadAmpCircuits{,Gen1,Amps,Other}.cpp`) — regenerate them with:
  `python3 tools/gen_amp_circuits.py plugin/src/effects/amphead/AmpHeadAmpCircuitsGen1.cpp`
- **Control mapping is by name, not position.** RB→bass, RM→mid, RT→treb.
  Position-based only for duplicate control names (eser, vox). RV (volume)
  is skipped — it's not a tone control.
- **`activeBands()` masks come from the tone-stack reference models**, not manual
  editing. The mask bits: RB=bass(1), RM=mid(2), RT=treb(4).
- **Self-test is the gate.** `UiTestbed --selftest` must pass before any exe
  is staged. The `activeBands() masks match empirical knob sweep` test catches
  generator/mask mismatches.
- **No exe ships without: regenerate → g++ -fsyntax-only on all 3 TUs →
  rebuild → self-test → user verifies → commit.** Never build a broken exe.
  Never commit before the user verifies.
- **Adding/removing a circuit** = edit the model files in
  `tools/tonestack-models/` + the MODELS list in the generator + re-run the
  generator. No manual table edits in the C++.
- **Provenance anchor:** Slightly-technical.rs tone-stack-lab is the user's
  modeling provenance ("a starting point, not the end goal") — anchor tonestack
  voicing claims to its nodal-analysis solves; every deviation is a deliberate,
  documented adjustment.
- **Degenerate-corner cure pattern (27b697ee):** guard at the generated
  dispatcher chokepoint — `computeCircuit` floors any pot argument below
  `kDegeneratePotFloor` (1e-3) and re-evaluates ONCE when the numerator is
  all-exactly-zero — rather than per-circuit. One guard protects every consumer
  (ratio path, RAW fallback, deviation filter, tests) and stays byte-identical
  off-corner; pin it with a census test + golden byte-identity
  (`test/src/amphead_degenerate_corner_tests.cpp`).
- **Asymmetric pot law (Static voicing):** a symmetric ±G pot law is
  minimax-limited against anchored movements that differ below/above noon; use
  per-side (down/up) least-squares fits + a bounded corner-stack safety valve —
  tracks the real circuit far better while keeping noon bit-exact.

## Which interface is the "real" one (2026-11-21, user)
- **The NODE VIEW is the main interface, NOT the gallery tile.** When a feature is about a block's controls, verify it in the NODE VIEW strip (the node interface), not the gallery tile. The gallery tile has a PHYSICAL knob-widget limit (10 param slots: knobA_-knobH_ + sigKnob_ + modKnob_), so a >10-knob face can't render there without adding widgets + a special layout. The node view strip is a DYNAMIC `std::vector<Knob*>` (NodeView.cpp) driven by a per-kind spec (the cabinet's 23 knobs come from `cabinetKnobSpecs(b)` in plugin/ui/views/nodeview/CabinetKnobSpecs.h, iterated by BOTH `rebuildStripKnobs` + `updateStripKnobValues`), so it can show any number of knobs. **Verify new block faces in the node view strip, and use a shared spec function for >8-knob faces (see the cabinet pattern + test/src/strip_knob_tests.cpp CabinetEveryKnobSpec).**
- **EVERY new effect block MUST be added to the node Add Block menu** (`AddTile::menuItems()`, plugin/ui/views/gallery/AddTile.cpp — the `onAddEffect(blockId(), "<id>")` rows). That menu is the ONLY way to insert a block into a chain from the node interface, which is the primary development surface. Engine + gallery (EffectTile/EffectParams) + node-strip rendering + tests do NOT make a block reachable — Retro Reverb was fully wired everywhere else but missing from the AddTile menu, so it was invisible in the primary UI (user catch, 2026-11-23; the old failed 22-mode attempt had been removed from this menu and the rewrite never re-added it). New-block wiring checklist: engine + ChainBlock params + setBlockParam whitelist + prepareChainBlock re-arm + **AddTile menu entry** + node strip spec + EffectTile/EffectParams + tests.

## Build parallelism (2026-11-29)
- **Always build with `-j12`, never bare `-j`/`-j32`.** The box has 60 GiB RAM; a 32-way build peaks at ~48 GB and OOM-kills the compilers plus every sibling in the pi-web.service cgroup (subagent runners, servers). `-j12` uses ~9-24 GB. See .pi/lessons.md 2026-11-29.
- **Before ANY heavy C++ build, check what is already compiling** (`ps aux | grep cc1plus`) and keep the TOTAL at ≤12 jobs — a stacked 32-way peak OOMs the cgroup even when each build alone would fit.
- **ccache is on by default (2026-12-05):** the root CMakeLists hooks `ccache` as `CMAKE_C/CXX_COMPILER_LAUNCHER` (option `T3K_USE_CCACHE`, default ON) before JUCE/CPM targets are created, so fresh wave build dirs hit the shared machine cache (~/.cache/ccache, 10 GB) for the ~2000 JUCE objects instead of recompiling; disable with `-DT3K_USE_CCACHE=OFF`.

## Test authoring & efficiency rules (2026-12-05, post sharding/split waves)
- **Every new test lands in the default `script/test-dsp.sh` tier unless it is timing-sensitive or a pure diagnostic.** µs-level budgets, relative CPU-ratio guards, and calibration printers go to the BENCHMARK tier (`--bench`) — they flake under parallel load and must never gate a default run. The default run must stay parallel-safe by construction.
- **No single TEST over ~30 s.** Split aggregates into per-case / per-mode / per-knob TESTs (the split-wave convention; RackReverb's sweep via `T3K_SWEEP_KIND_PER_MODE_TEST`, all_params_sweep_tests.cpp:705). Failure granularity = per-case; a 6-minute opaque blob is a defect. Suites whose default-tier weight exceeds the ~30 s bin target go in `SHARD_TEST_GRANULAR_SUITES`.
- **Tests are self-contained:** fresh engine/fixture per TEST (shards run as separate processes — no cross-test state, no shared mutated globals).
- **Adding/renaming/splitting a test = update EVERY name-keyed registry** in script/test-dsp.sh (SHARD_PLAN, LPT weight table, per-entry rationale tier lists, KindSpec/toggleParam tables) and re-pack. Verify coverage against the BINARY (`--gtest_list_tests`; default tier = total − bench), never grep — macro-generated TEST names are invisible to literal source greps.
- **The efficiency metric is the sequential-weight PACKING FLOOR** (LPT over measured per-test weights), not absolute wall time — absolute walls swing ~1.5× with machine load; re-measure on a quiet machine for A/B claims. Current reference: 1215 default tests, heaviest indivisible unit 30.7 s, packing floor 144.1 s.
- **Gates run as a SINGLE heavy chain** (the 2026-12-05 OOM rule), `-j12` max, ccache on, and never edit sources while a gate run is in flight (corrupts attribution).
- **Regression pins must be demonstrated to fail pre-fix**; off-state/"generates nothing" claims are proven by seed-invariance (two RNG seeds → bit-identical renders), and probes render through the house kBlock loop (processStereo clamps per call).
- **Run the BROAD gate filter before declaring green** — a narrow filter can miss a regression (2026-12-08: a ConvolutionExport test failed only under the broad `*Reverb*` filter, invisible to the family-narrow one).
- **When a fix changes behaviour a test asserted, correct the test's INPUT to the right regime — never weaken or delete the assertion** (2026-12-08: WholeIrIdentityLengthAndLevel moved to the native width, kept its length/level checks, and the corrected behaviour got its own new test).

## Engine-contract rules (2026-12-08 conv/budget audit)
- **Enforce a contract at the ENGINE level (clamp/sub-slice internally) rather than assuming caller alignment** — it protects every caller at once (S2 BudgetConvolver grid-straddle: sub-slice FILL + `pos_ >= kFrame` carry protects both the conv and cabinet consumers).
- **An IR kernel must be FULLY resampled to engine rate BEFORE any head/tail split, with normalisation applied POST-resample** (JUCE `Normalise::yes` order); a split consumer expects both halves at engine rate (S1 fix in ConvolutionReverb.cpp AND IRCabinet.cpp).

## Attribution grep at commit time
- **Run the brand-token attribution grep against the FINAL staged content at commit time** (`git diff --cached` added lines, case-insensitive, over the banned-token list), never against an earlier audit — comments added after the audit re-introduce banned tokens (2026-12: EchoPre3/Monarch provenance comments slipped in post-audit). Zero hits required; if hits, de-brand comment-only and re-grep.

## Parallel worker lanes (multi-agent git hygiene)
- **Every parallel-worker commit uses an explicit pathspec** (`git commit -m '...' -- <paths>`) — never bare `git commit` on a shared index: a bare commit sweeps a concurrent worker's uncommitted files into the wrong commit.
- **A lane's completion notification is not proof of an artifact** — exploration-only lanes can return reports with zero tree edits; verify the deliverable exists (`git log`/`git status`/grep the symbols) before marking a task done.
- **ALWAYS set `options.timeoutMs` when dispatching subagents** — workers/reviewers otherwise die at the 30-min default mid-build.
- **Set a subagent/task lease (`leaseSeconds`) covering the expected worker duration, or heartbeat it** — a default 30-min lease expired under a ~56-min worker and blocked its completion (2026-12-08).
- **`git log -S 'name'` finds commits that changed a string's OCCURRENCE COUNT** (e.g. a test's introduction), not body edits — to find the commit that changed a test/function body use `git log -G 'regex'` or `git log --oneline -- <file>`.
- **Cross-verify across parallel lanes:** have a second lane execute/review the first lane's code before acceptance — lanes that run each other's code catch bugs the author misses (2026-12-08: the Static pot-law worker running the combined tree caught the corner-fix worker's failing test — a `const char*` pointer-equality comparison in findStyle that must be `std::strcmp`).

## Session lessons (2026-12-09 studio-compressor latency wave)
- **Fence concurrent workers by file ownership + per-wave build dirs:** parallel workers sharing this repo each get an exclusive set of files to edit AND their own `build-<wave>/` dir (`build-*/` is gitignored) — overlapping write ownership clobbers uncommitted work that commit pathspecs never catch.
- **Pin behavior changes with frozen references from git history** (None-pin / HQ-freeze): capture golden renders/tiles at the pre-change commit and diff the new code against them — never trust code-path reasoning about which latency modes a change touches.
- **Budget-conditional features stop-and-report:** when the latency/CPU budget cannot be met (e.g. Stan's AA wraps), stop and report — never silently degrade quality or silently overrun the budget.
- **Verify documented artifact expectations against the real artifact:** a stale size/count (the 41-43 MB exe range vs the real ~19-20 MB) turns correct builds into false failures — re-measure and fix the doc before using it as a verification target.

## Session lessons (2026-12-09 retro reverb audit + fix wave)
- **Lazy arming must be prepare() THEN activate()** — activate() alone leaves CircuitControl::table_ null (silent dead engine); same class as the Spring prepare lesson.
- **Build one-time static kernel tables (~56 MB / ~390 ms) on the prepareToPlay thread** (prepareAll) — first-use construction on the audio thread stalls playback ~382 ms.
- **decay=0 is minimum-decay, not silence** (RetroReverb) — corner tests assert the decay law, never a silence floor; and XL setParams is order-dependent, so bit-identical round-trips apply mode last.
- **Host callbacks are already wrapped in juce::ScopedNoDenormals** — per-effect FTZ|DAZ guards protect direct engine consumers (DspTests/testbed); effects never cross-include each other's headers.

## Session lessons (2026-12-10 RackReverb audit + improvement program)
- **Guard stereo/decorrelation changes with UNCORRELATED stimuli** (independent noise per channel) + percept metrics (crest/centroid/definition): mirror/identical-input guards are blind — combInL==monoIn exactly on correlated input, so the C3 per-channel early-feed change sailed past every mirror test.
- **"Drier/wetter" regressions live in transient structure** (crest, ER-to-late energy, mono-vs-per-channel feed), not level/smoothing — linear post-filtering cannot move them (subtractive steals RMS and RAISES crest; additive adds comb ripple). Bisect user dryness reports by reverting one wave at a time on a scratch build, measuring crestE/centroid/erDb before proposing fixes.
- **Perceived dryness can be CLIPPING, not character** — the standalone output stage has no limiter; render at the user's actual feed level (-6..-8 dBFS at master 0) and check peak-in-FS (Room's 7.34 FS peaks hard-clipped = "+17 dB crunch") before theorizing.
- **Post-gain calibrations AFTER engine saturation (kModeGain-style) make the engine level-linear at user level** — the saturator never engages; missing "glue" may be transient-structure loss from a later refactor, not missing compression. Compare crest at matched RMS across builds before restoring any compressor.

## Session lessons (2026-12-11 RackReverb early-knob-law extension wave)
- **Preset-consistent knob/gain mappings belong in ONE shared law function** (the RackReverb early-feed pattern; generalizes to any effect): one law with fixed points at the preset positions (identity below design), routed through EVERY gain-derivation path — never per-mode duplicate math that can drift. Pin it with a mapping-table guard (every knob position × preset hits its fixed point) plus a max-position design-band guard (max control lands inside the design's intended band).

## Session lessons (2026-12-11 RackReverb early-cap 0.20 + shrink-law ceiling wave)
- **Voicing directives that supersede earlier user-requested character must carry a documented veto window in BOTH the code comment and the commit** (pattern: history note, newer directive, "retest after this wave") — applies to ANY preset-table change; e.g. the Rich Chamber 9 / Rich Plate 16 early caps 0.15→0.20.

See .pi/lessons.md for 255 timestamped gotchas & lessons learned; read the matching entry before hitting a known trap again.

## Session lessons (2026-12-15 amp-tremolo wave)
- **Face-domain law:** knob faces are normalized 0..1; signed/skewed scales map via (n−0.5)·span — liveness sweeps catch dead knobs, endpoint pins catch squashed ranges (.pi/lessons.md 2026-12-15 07:39).
- **Preset-bar reveal law:** refreshModeLine's TWO if-chains — the second chain's list reveals the bar; the first-chain reveal was squashed by the final else (fixed). TileShot never paints preset buttons → real-app `UiTestbed --capture` is the standard (.pi/lessons.md 2026-12-15 07:39).
- **New-kind preset wiring = 4 places:** presetCapture + presetFactoryTable (zero-seed, all params, real units) + reveal branch + verbatim-rows law test (.pi/lessons.md 2026-12-15 07:39).
- **UiTestbed pins are outside test-dsp.sh/CI** — they drift silently; run them explicitly after UI waves (.pi/lessons.md 2026-12-15 07:39).
- **prepare() resets DSP state, never param identity** (the restore funnel pushes before prepare) (.pi/lessons.md 2026-12-15 07:39).

## Session lessons (2026-12-17 StudioCompressor CPU-campaign closeout)
- **Capture gate-line suite counts from the COMMITTED tree after zz-cleanup** — worker runs carrying temp tests produced stale totals twice in this campaign (.pi/lessons.md 2026-12-17 07:25).
- **SIMD float→int ports: `_mm_cvtps_epi32` ROUNDS (MXCSR), scalar `static_cast` TRUNCATES, NEON `vcvt` rounds** — round-then-correct + fuzz vs the scalar baseline; pre-existing cross-arch divergence (NEON rounds vs scalar truncates, MultiCompOptoOutputCurve.hpp:143 vs :80) is an owner-ruling report item, never a silent fix (.pi/lessons.md 2026-12-17 07:25).
- **DSP-cell A/B: burn in on a THROWAWAY engine instance (8192 blocks) before measuring** — never burn the measured engine in place (dark-history accumulators settle to a different attractor: prepare +29%/advance −19%); median-of-per-block-times, not means (.pi/lessons.md 2026-12-17 07:25).
- **Campaign/audit evidence primary copy: `~/.pi/agent/campaign-evidence/`** — /tmp is ephemeral (a host reboot wiped a campaign's evidence mid-audit); subagent runs do not survive reboots either (resume → "Async run not found" → re-dispatch fresh) (~/.pi/agents.md 2026-12-17 07:25).
- **Source-level ABI/call restructuring of force-inlined per-pair law fns is an x86 INLINING TRAP** (measured null ×2, 18.6-22 KB clones) — restructure only across real call boundaries (~/.pi/agents.md 2026-12-17 07:25).
- **Perf-ruling precedent: sub-target-but-RESOLVED (zero distribution overlap under interleaving) = commit with honest documentation**; the NULL/revert clause reverts only within-noise-or-negative (~/.pi/agents.md 2026-12-17 07:25).

## Session lessons (2026-12-17 C-1 Chorus feature closeout)
- **Contract-first parallel dispatch:** dispatch writer lanes against a FIXED shared contract; residual cross-lane drift concentrates in shared pinned externals — reconcile those in ONE integration lane; verify each lane's deliverable EXISTS in the tree before marking done (.pi/lessons.md 2026-12-17 18:45).
- **Integration-lane handoff hygiene:** strip your own INTEGRATOR/placeholder comments before handoff; reviewer checks help copy vs mode law + UI-mirror param-space parity (a {0,1}-quantized mirror of a continuous 0..1 engine param is a drift defect — fast-follow, never silent) (.pi/lessons.md 2026-12-17 18:45).
- **Digest pins LAST, caps from medians:** record digest pins only after every engine edit lands (the digest hashes engine behavior); CPU cap = 3×-worst of measured medians with the numbers + load conditions in the cap comment (.pi/lessons.md 2026-12-17 18:45).
- **Exploration-heavy lanes must write EARLY (or have exploration capped):** a lane that dies of context exhaustion with zero writes wastes its whole budget — early writes/checkpoints keep the deliverable on disk (~/.pi/agents.md 2026-12-17 18:45).
- **Serialize full-suite verification runs across lanes:** if the tree is unchanged since an earlier green run, REUSE it instead of re-running concurrently (timing-guard flake risk) (~/.pi/agents.md 2026-12-17 18:45).

## Session lessons (2026-12-17 C-1 Chorus follow-up closeout — peak-meter removal, vibrato spread fix, UI wave, wiki correction)
- **Diagnosis-lane patches are HYPOTHESES:** the implementing lane measures a scout's recommended fix against the task's own acceptance laws before shipping; a contradiction escalates (contact_supervisor), never a silent ship or a silent re-law (the wet-substitution patch measured +6 dB double-count at spread=0; the approved keepWet = 1 − spread·gate satisfied every property) (.pi/lessons.md 2026-12-17 20:59).
- **A pinned law test can ENCODE the defect:** VibratoMutesDry pinned the silent-left-ear bug as law; when a law test asserts user-perceptible behavior (silence/level), question whether the law is intended; guard mode × routing CROSS PRODUCTS with perceptual invariants (neither-ear-silent + toggle parity — SpreadToggleLevelParity) (.pi/lessons.md 2026-12-17 20:59; merges fb-1797562458801-92760).
- **Mid-wave user amendments → capture spec + QUEUE behind the one-writer law**, never interrupt the running writer; bundle the UI directives (grey-out, continuous Spread knob, Gain rename, CE-1 icon) into ONE coherent pass so shared surfaces change once (.pi/lessons.md 2026-12-17 20:59).
- **openwiki worker fallback (verified):** with the pi openwiki_* tools outside a worker's allowlist, drive the actual `openwiki mcp` stdio server through a small stdio client — full lifecycle (begin update → submit_plan with deferUnplannedClaimIssues → next_page/claims → finish), server-side state writes, hand-written page prose only (~/.pi/agents.md 2026-12-08 21:53 refinement).
