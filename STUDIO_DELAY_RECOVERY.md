# Studio Delay Improvement — Session Recovery Note (2026-12-05 ~23:59)

Session was cut short by a pi-web server shutdown mid-Wave-0. This note is the
resume point for the next session.

## Goal
User: Studio Delay's 17 modes "don't change much" — audit + improve.
Approved plan (user m00125): keep all 17 modes; Wave 0 = dead-knob bug fixes;
Wave 1 = per-mode unique character DSP. Specs tracked in pi session
(spc-1796542892781-56119 parent, spc-1796543233825-92269 Wave 0).

## Audit artifacts (READ THESE FIRST)
- Empirical audit (measured matrices, knob liveness, collisions):
  ~/.pi/agent/sessions/--home-jamborinski-dev-git--/subagent-artifacts/3d4b9934-1e69-41d3-92e9-ebf6d9718b12_worker_output.md
  Probe code kept in working tree: test/src/studio_delay_audit_probe.cpp
  (+ test/CMakeLists.txt, script/test-dsp.sh BENCHMARK tier registration).
  Run: ./build/test/DspTests_artefacts/Release/DspTests --gtest_filter='StudioDelayAuditProbe.*'
- Static audit (mode×knob wiring table, bugs B1-B6):
  ~/.pi/agent/sessions/--home-jamborinski-dev-git--/subagent-artifacts/outputs/e5d127e7-b483-41c7-917a-bfc4e97bd5ac/context.md
- Repo DSP primitive inventory (what to borrow for Wave 1):
  ~/.pi/agent/sessions/--home-jamborinski-dev-git--/subagent-artifacts/outputs/4a31b3a7-6f89-444e-8266-fd2d330f9234/context.md
- External research menu (15 ingredients w/ equations + sources):
  ~/.pi/agent/sessions/--home-jamborinski-dev-git--/subagent-artifacts/outputs/4a31b3a7-6f89-444e-8266-fd2d330f9234/research.md

## Key measured findings
- At defaults: Digital=Pitch=PhaserDDL=Quartz BIT-IDENTICAL; BBD=PitchDuck;
  Tape=TapeDuck (ducking-gated); BBDuck≈BBD (0.0099); Ghost≈Analog (0.049).
  17 modes → ~11 distinct sounds.
- Mod knob bit-inert in 12/17 modes (rate law StudioDelay.cpp:474 ×0.05/sr +
  wrap-only LFO :19-27); modRate dead in Pitch/RichPitch (:206 fixed phase,
  :529 discarded output); diffSize dead in RevPitch/PhaserDDL; dcBlock fake
  scalar gain (:550-551); shared-branch tone depth 0.1 marginal (:468-469);
  Duck knob UI-visible but engine-inert outside modes 3/6/10.
- Baseline suite was 1215/1215 green before changes.

## Wave 0 status: COMPLETE + GREEN (finished 2026-12-05 ~23:59, before shutdown)
All 6 fixes landed, 5 new pins, sweep exemption removed, full tier 1220/1220 green,
working tree UNCOMMITTED. Full report:
~/.pi/agent/sessions/--home-jamborinski-dev-git--/subagent-artifacts/938d9d96-2dd3-4ca9-838f-6cecf838ee58_worker_output.md
Probe after-numbers: Mod LIVE all 17 (1.28-1.39); modRate Pitch 1.408 / RichPitch 1.390;
diffSize RevPitch 1.402 / PhaserDDL 0.314; dcBlock real DC removal (0.054-0.126).
Wave 1 follow-up flags from worker: PhaserDDL diffSize is discrete 2/4-section law;
resample tap modulation includes a removable `tri` triangle term; dcBlock 32 Hz corner
is an ear-check flag.

## Wave 1 status: COMPLETE + GREEN (2026-12-06 ~08:15)
All 17 modes now have always-on signature character. Pairwise nrmsd min 0.0000→0.1176
(defaults) / 0.1581 (Mod=0.5/Density=1); 16 new pins; full tier 1236/1236 green;
CPU worst ~1% core stereo. Full report:
~/.pi/agent/sessions/--home-jamborinski-dev-git--/subagent-artifacts/224e4b14-a869-4a4f-b646-296e5302032a_worker_output.md
Everything (Wave 0 + Wave 1) UNCOMMITTED, HEAD 4854689. Next: user ear-check, then
session-closeout (commit + openwiki update + push).

## Wave 2 status (2026-12-06 ~09:12)
- Wave 2A (audio fixes) COMPLETE + GREEN: continuous-interp wobble reads replaced
  integer-quantised taps (clicks were timing discontinuities; conv-tanh precedent
  was amplitude-domain-only — supervisor approved Option A with 2 documented pin
  retunes), noise-hiss reductions (BBD/Tape families), Quartz/Pitch rs smoothing,
  HiFi/Clarity contrast up. Report:
  ~/.pi/agent/sessions/--home-jamborinski-dev-git--/subagent-artifacts/b20fa14e-2fc4-4852-a406-c2d919086b4f_worker_output.md
- Wave 2B (renames + Width knob) RELAUNCHED as run 6f35c357-b6c0-4f0a-adad-c7af274efbfe
  (previous attempt died to model-routing 404: subagent default alias
  radiance/qwen4-sub200k no longer served — radiance now serves qwen3.8-27b-heretic;
  relaunch pinned model: radiance/qwen3.8-27b-heretic). Scope: label renames
  (Feedback/Mod Depth/Comp/Soft/Diffusion/Smear/Stereo Offset, EQ→HPF/LPF w/ Hz faces),
  10 mode renames (Modulated/Crisp/Crystal/Phased/Glossy Pitch/Reverse Pitch/Shiny Tape/
  Pitch Duck/BBD Duck/Tape Duck), new house-scheme-(a) Width knob, full wiring + pins.
- Wave 3 QUEUED (spec spc-1796574994799-63586): +3 modes Tremolo (Mod), Opto (Analog),
  Trance Gate (Duck) → 20 modes. Runs after 2B.
- Specs: parent spc-1796542892781-56119 (met for waves 0-1 scope); renames
  spc-1796574735931-50923 (+mode renames spc-1796574827986-64730); width
  spc-1796574735931-27765; audio fixes spc-1796574735940-79725 (2A done).
- Everything UNCOMMITTED, HEAD 4854689. After 2B + Wave 3: user ear-check build,
  then session-closeout.

## Wave 2 status: 2A + 2B COMPLETE + GREEN (2026-12-06 ~09:52)
- 2A audio fixes: continuous-interp wobble reads (click fix, −36% tick energy), noise
  taming, Quartz/Pitch rs smoothing, HiFi/Clarity contrast. Report:
  .../subagent-artifacts/b20fa14e-2fc4-4852-a406-c2d919086b4f_worker_output.md
- 2B renames + Width: labels (Feedback/Mod Depth/Mod Rate/Rep LPF/Rep HPF/Diffusion/
  Smear/Comp/Soft/Stereo Offset), 10 mode renames (Modulated/Crisp/Crystal/Phased/
  Glossy Pitch/Reverse Pitch/Shiny Tape/Pitch Duck/BBD Duck/Tape Duck), new house
  scheme-(a) Width knob (full wiring, node strip 21 slots perRow 11), 3 width pins,
  sweep swept=36 exempt=0, suite 1239/1239. Report:
  .../subagent-artifacts/15c6d061-11a6-4bb8-bbdc-3a5de2a128bd_worker_output.md
- 2B open notes: pi-lens ChainBlock.h blocker = LSP env false positive (real build
clean); pre-existing gallery-face defect (studioDelay/bbdDelay no resized() branch →
  overlapping tile knobs) = product decision, NOT fixed; node-strip 2-row layout
  code-reviewed only (no screenshot harness).
- Config cleanup done: 27b refs purged from Pi config (extensions/subagent/config.json
  → radiance/qwen4-sub200k, models.json entry removed, harness/agents.md lessons
  rewritten). Subagents route ONLY to the sub200k alias now.
- Wave 3 DISPATCHED (2026-12-06 ~09:53): +3 modes Tremolo(17,Mod)/Opto(18,Analog)/
  Trance Gate(19,Duck) → 20 modes; spec spc-1796574994799-63586 (in progress).
- Everything UNCOMMITTED, HEAD 4854689. After Wave 3: user ear-check build,
  then session-closeout (commit + openwiki update + push).

## Wave 4 (UI polish + Air) COMPLETE (2026-12-06 ~11:01)
- modeCombo_/modeCycle_ bounds on gallery faces; compact title "SDelay".
- Renames: Stereo Offset→Offset, Rep LPF→LP EQ, Rep HPF→HP EQ.
- Strip re-seat: row1 (9) Mix,In,Out,Time,Feedback,Offset,Width,Mod Depth,Mod Rate;
  row2 (9) LP EQ,HP EQ,Air,Diffusion,Smear,Comp,Soft,Style,Duck + T1-T4 hidden
  (slots 18-21); Duck grey-out idx 17 (modes 3/6/10/19); kMaxKnobs 22.
- NEW Air knob: wet-side RBJ high-shelf 8 kHz, gain=air·6 dB, bit-identity at 0,
  full wiring surface, strip-only, sweep-live. Params air appended after width.
- Tests: 18/18 + 99/99 + 27/27 + sweep green; PNGs in dist-win/earcheck/.
- Report: .../subagent-artifacts/cab4522d-3b86-4030-9321-7f05f1e53a8e_worker_output.md
- Windows build WITH everything: workflow d369b51c step 2, worker 4b26a89d (running).
- Specs all met except parent closeout: after ear-check → commit + openwiki update
  + lessons + push (session-closeout skill).

## Wave 0 brief (for reference / partial-recovery verification)
Worker run id: 938d9d96-2dd3-4ca9-838f-6cecf838ee58
Session log: ~/.pi/agent/sessions/--home-jamborinski-dev-git--/2026-12-06T07-34-55-694Z_01a24a46-fbce-77cf-bb60-d965b29b6ae6/938d9d96-2dd3-4ca9-838f-6cecf838ee58/run-0/session.jsonl
Brief (6 fixes, no commits, pins + full suite + probe before/after):
1. Mod live in all LFO modes (fix DOA rate law; mod=0 stays bit-exact).
2. modRate drives Pitch/RichPitch resampler; actually sum resampler output.
3. diffSize honored in RevPitch (13+4 hardcoded :607) + PhaserDDL (:604-606).
4. Real one-pole DCX for dcBlock (house impl: plugin/src/effects/delay/Delay.cpp:405-413).
5. Shared-branch tone alpha depth 0.1 → 0.3 (:468-469).
6. UI: grey Duck knob outside modes 3/6/10 (EffectParams.cpp:85-132, EffectTile, NodeView).
Tests: pins in test/src/studio_delay_tests.cpp; possibly remove sweep exemption
test/src/all_params_sweep_tests.cpp:206-210; full ./script/test-dsp.sh green.

## NEXT SESSION: recovery steps
1. `git -C /home/jamborinski/dev/git/tone3000-plugin-effects status && git diff --stat`
   — determine which Wave 0 edits landed (worker wrote to disk as it went;
   build/test phase may have been killed mid-run).
2. Optionally inspect the worker session log above for how far it got.
3. Resume or re-dispatch the worker with the remaining checklist (its edits are
   additive; verify each of the 6 fixes independently, then tests).
4. House rules: builds -j12 never bare -j; identity-at-neutral per stage; no
   alloc in process(); loop gain <1; DspTests excludes GUI sources.
5. After Wave 0 green: user ear-check, then Wave 1 (per-mode signature DSP,
   mapping in the empirical-audit conversation; acceptance gate = no
   bit-identical / nrmsd<0.05 pairs at defaults + knob-liveness pins + suite).

## Session update 2026-12-06 ~11:46 (post batch-1 renames)
- Batch-1 renames LANDED green (worker f25e3105, suite 1246/1246): 7 Reverse Pitch→Bloom, 8 Modulated→Drifter, 13 Glossy Pitch→Lush, 14 Phased→Phase; heading Mod→Motion; family swap Digital{0,4,7,11,15}/Motion{1,8,13,14,17}; pins added (effect_ui_scale_tests.cpp:394-400).
- User decisions: Texture family (heading Duck→Texture; Trance Gate stays in Texture); renames 3→Grain Waver, 6→BBD Squash, 10→Worn Tape (renames-only, no DSP change); global Duck approved; Shiny Tape Option A chrome DSP approved; Grain Waver vs BBD Squash must be distinguishable at defaults (Mod test: waver works, defaults too subtle — spc-1796586299012-79277); waver-default raise is per-mode measured (Pitch likely untouched, Lush candidate).
- IN FLIGHT: combined worker 052c710f-24ba-4f6a-96fa-bee13bab054e — global Duck + Texture renames + Shiny Tape chrome DSP + 3-vs-6 differentiation, one pass, full suite + 190-pair sweep, no commit/no Win build.
- NEXT after worker lands: final Windows rebuild via generate-windows-build-and-host-via-lan skill (port 8799 server must survive), user ear-check, then closeout skill on user go.

## Session update 2026-12-06 ~12:45 (Wave 4 COMPLETE)
- Combined worker 052c710f DONE, all 7 jobs green; report /tmp/sdwave/wave4-report.md (copy to repo? kept in /tmp — re-copy if lost). Suite 1256/1256 (+10 pins, 4 retunes, 3 renames). 190-pair min unchanged (A 0.0880 / B 0.1592). Duck LIVE in all 20 modes (Trance Gate excluded from global multiply, measured double-dip 0.2416 vs 0.6211). Texture renames in (Grain Waver/BBD Squash/Worn Tape). Shiny Tape chrome DSP (gloss 6.8k+0.32, bias-leak ×(0.5+colorDrive), asymmetric knees +1.0/−0.8). Waver bases: kSigWaverBase=7 (1/3), kSigLushWaverBase=9 (13); Mod=0 arrival sd 5.9→41/41/53 (±8 cents). 3↔6 0.5680→0.6876. Crystal noise fixed (readAt for all modes; Lagrange-5 deleted) + peak 3.5dB Q1.8. Bloom: kSigRevEnvK 0.55, TCs 110/420ms, smear 0.9; sustained 0.2871→0.8570. CPU worst Tape 0.49% core.
- Ear-check list in wave4-report.md (9 items; notable: Mod-max waver +33% on 1/3/13; Bloom smear g=0.9 strong, one-constant backoff).
- IN FLIGHT NEXT: verification wave (spec spc-1796586735194-79967) — 20×20 defaults matrix output + knob-extreme/sustained layer + 20-WAV audio gallery served at http://kubuntu-desk.local:8799/earcheck/wave4-modes/ (new subdir under existing dist-win server root; NEVER touch the 8799 listener).
- AFTER verification: final Windows rebuild (skill generate-windows-build-and-host-via-lan), user ear-check, then session-closeout on user go. HEAD still 4854689, everything uncommitted.

## Session update 2026-12-06 ~13:21 (Verification wave COMPLETE — clean)
- Worker 8eb180aa done: NO DSP changes needed (all gated scenarios pass). Full 20×20 defaults matrix ≥0.05 (MIN BBD↔Analog 0.0521; thin cluster 02-bbd/11-sheen/16-analog 0.052/0.072/0.075 → user A/B decides). Extreme layer CASE B all ≥0.05; pure-sine CASE A trio sub-floor = stimulus physics, documented. 5 Wave-4 pins green. Suite 1256/1256; CPU worst Worn Tape 0.46% core.
- Gallery LIVE: 24 WAVs at http://kubuntu-desk.local:8799/earcheck/wave4-modes/ (20 modes NN-name.wav + ctx-bloom-sustained-440 / ctx-pitch-mod0-glide / ctx-digital-a,b). Full report /tmp/sdwave/wave4-verify-report.md; raw /tmp/sdwave/verify-*.txt. New tests: BrightStimulusModeMatrix, ExtremeSustainedMatrix, EarGalleryWavs (probe 969 lines/6 tests; bench registration script/test-dsp.sh:166-168).
- Spec spc-1796586735194-79967 marked met. 21 specs met total.
- IN FLIGHT: final Windows rebuild worker (skill generate-windows-build-and-host-via-lan) — build current dirty tree (all waves 0-4 + verification), serve via existing 8799 listener (NEVER kill PID 349329), preserve dist-win/earcheck/ gallery, report exe URL + md5.
- AFTER rebuild: user ear-check (gallery + Windows build; wave4-report.md 9-item list) → closeout on user go (session-closeout skill: commit + openwiki update + lessons + push). HEAD still 4854689, everything uncommitted.

## Session update 2026-12-06 ~13:22 (Final Windows build DONE)
- Build TONE3000-win-20261206-132216: exe http://kubuntu-desk.local:8799/TONE3000-win-20261206-132216/TONE3000.exe, md5 683d05654b1f6fd467282dc4e26700d5, 42 MB, rc=0, includes ALL waves 0-4 + verification (HEAD 4854689 + dirty tree).
- 8799 listener PID 349329 untouched; gallery 24/24 WAVs still 200.
- LESSON FOR CLOSEOUT: script/win-standalone.sh hardcodes --parallel $(nproc) (=32 here) — violates the -j12 OOM rule; worker worked around with `taskset -c 0-11` (nproc respects affinity). Candidate fix: cap the script's parallelism or document the taskset wrapper. Record in sessions-lessons-learned at closeout.
- NEXT: user ear-check (Windows build + gallery + wave4-report.md 9-item list) → closeout on user go (session-closeout skill).

## Session update 2026-12-06 ~13:42 (Wave 5 dispatched)
- User ear-check on final build TONE3000-win-20261206-132216 + gallery: "all the digital modes sound very similar some identical, BBD and Grain Waver sound similar with mod depth at 0".
- Wave 5 worker dispatched: (1) digital family {0,4,7,11,15} diagnose with MUSICAL stimulus (bright-stimulus matrix missed it), strengthen brand-appropriate always-on signatures, all 10 pairs distinct, clean-lane constraints; (2) mode 3 vs 2 at Mod=0 — per-mode waver base / grain blend differentiation. Gates: family 10 pairs × 4 scenarios, 2↔3 × 3 stimuli, 190-pair sweep, suite, gallery re-render for changed modes.

## Session update 2026-12-06 ~13:53 (Wave 6 idea registered)
- User proposal (m01009): borrow from compressor effects — "perhaps move Opto to digital to replace one of the lacking voices and add replace the old Opto with Opto tape". Reading: Opto character → Digital family slot (replacing a weak voice); old mode-18 → "Opto Tape" (opto + tape color), Analog family stays 5.
- NOT specced yet (tentative "perhaps" + ambiguous which voice is replaced) — pending user confirmation + scout report.
- Read-only scout dispatched: compressor asset inventory (plugin/include/effects/compressor/), tape color blocks (TapeSaturation etc.), RackDelay bit/sample-rate cross-check, Digital-family signature report (weakest-voice candidate), Wave-6 touch points (family menu NodeView.cpp:~3417-3449, pins, kNumModes).
- TIMING: Wave 6 = family reorg AFTER Wave 5 (13a1c53c, in flight with 2-D dose map + BBD/GrainWaver@0 + Analog warmth) lands — no concurrent edits to the same cases.

## Session update 2026-12-06 ~13:52 (scout report + compressor provenance corrected)
- CORRECTION: TWO compressor codebases exist — (1) StudioCompressor effect (EffectKind::StudioCompressor, effects/studiocompressor/, 8-character MC-2-style: OPTO/FET BLUE/VCA/BUS/FET BLACK/STUDIO VCA/DIGITAL/PARALLEL, dedicated MultiCompOpto* engine family) and (2) generic Compressor (EffectKind::Compressor, effects/compressor/, 5 laws VCA/Tube/Opto-2A/FET/VariMu). Studio Delay mode 18 borrowed from the GENERIC one (StudioDelay.h:406-416 cites effects/compressor/opto/Compressor_Opto.h; constants match; zero cross-refs to studiocompressor engine). Parent's initial "only one compressor" claim was wrong — user corrected.
- Scout report (58d0dad4, artifact on disk): compressor menu, tape blocks (softClipLut :341, tapeCoreStep :202, 3-LFO wow :1021-1042, hiss/dropouts :1340-1372, all already member functions), RackDelay two-rate facts (24kHz line, 8/12/16/24-bit quantize, TPDF, 1% crosstalk), family signature report — weakest voice = Sheen(11) (13-bit quantize + stereo-only crosstalk; collides with Crystal/Shiny Tape brands), recommend replace with Opto character; mode 18 → "Opto Tape" = keep in-loop opto detector verbatim + wet-side tape stack (tapeCoreStep + wow + low bed, Tape strengths). Touch points: NodeView family table :3423-3428 (display-only), pins effect_ui_scale_tests.cpp:405, studio_delay_tests.cpp:1315/:1487/:1510 must keep passing.
- PENDING USER DECISIONS (Wave 6): (1) Sheen as replaced voice? (2) Opto Tape recipe confirm? (3) mine Studio Compressor's 8 characters too (FET BLUE/BUS/STUDIO VCA/PARALLEL) or generic menu only?
- Wave 5 (13a1c53c) still in flight — Wave 6 dispatches after it lands.

## Session update 2026-12-06 ~13:57 (Wave 6 DECIDED + scrub specced)
- Origin scrub specced (spc-1796594031116-70613): duskaudio namespace (72 occ/29 files, effects/studiocompressor/) → studiocomp::; Dusk*.hpp ×6 → SC*.hpp; attribution comments rewritten; INVESTIGATION-studio-reverb-duskverb2.md tracking check + rename if tracked. USER BOUNDARY (m01162): attribution/naming ONLY — zero logic/constant/behavior changes; proof = suite green with zero retunes + grep-zero (duskaudio/Dusk/duskverb).
- Wave 6 DECIDED (spc-1796594230299-92242): mode 11 Sheen→"Opto" (Digital family; generic Opto-2A law in-loop downward-only on clean chain — Wave-3 precedent; Sheen's quantize+crosstalk retired, quantizeDither kept for LoFi). Mode 18→"Opto Tape" (Analog; in-loop detector VERBATIM + wet-side-only tape stack at Tape strengths: tapeCoreStep NAB-E + 3-LFO wow + hiss bed 1.5e-4; stability law: TapeSaturationIsUnityAtSmallSignal tolerance). User: "we can stick with the generic comp" — NOT the StudioCompressor MC-2 engine.
- MC-2 fact: StudioCompressor wraps duskaudio::MultiCompDSP "Multi-Comp 2 (MC-2) DSP core" (8 characters: OPTO/FET BLUE/VCA/BUS/FET BLACK/STUDIO VCA/DIGITAL/PARALLEL) — SSL Multi-Compander lineage; delay uses generic compressor law instead (loop stability + CPU).
- QUEUE: Wave 5 (13a1c53c, in flight) → scrub worker → Wave 6 worker → final Windows rebuild → ear-check → closeout on user go.

## Session update 2026-12-06 ~14:04 (push/rewrite sequence RESOLVED)
- Remotes: origin = https://github.com/Jamborinski/tone3000-plugin-effects.git (UNREACHABLE from this box right now), gitea = gitea-local:Jamborinski/tone3000-plugin-effects.git (local, private). Branch refactor/repo-organization is 273 ahead of origin. User: private local repo; "eventually once everything is scrubbed we will push."
- RESOLVED closeout sequence: waves committed → origin-scrub applied to tree → git history rewrite (filter-repo: messages+blobs+paths for all audit-flagged tells) → VERIFY (grep-zero across all history, build+suite green) → PUSH to gitea (force — hashes changed; private repo so safe). GitHub push deferred until the box has network access (closeout skill's "push to origin" step must target gitea instead; force-push origin later when reachable).
- History note: prior de-brand passes exist in history (6de3646 "chore(debrand)", 4854689 mentions "de-brand claims") yet duskaudio/Dusk survived — audit scout (cb61255c) will map exactly which commits carry tells so filter-repo targets them.
- Spec spc-1796594517528-32060 precondition (b) resolved by user m01298/m01299: private local repo, push-after-scrub.

## Session update 2026-12-06 ~15:06 (Scrub phase 1 COMPLETE → phase 2 dispatched)
- Phase 1 (worker e2c2be42) DONE, boundary-compliant: zero behavior changes, suite 1260/1260 (identical to Wave-5 baseline, ZERO pin changes), build clean, grep-zero proof with sanctioned residuals only. duskaudio→studiocomp (72/29), Dusk*→SC* ×6 (git mv), INVESTIGATION doc→research/studio-reverb-engine-investigation.md, 16 compute{Brand}→neutral (+generator regen byte-identical), AmpHeadAmpCircuitsFender.cpp→Gen1.cpp, Codex×17, [purged-symbol]+FET-76+"analyzed" purged (FetCompressor clean), Overdrive/Compressor/Delay/RetroReverb/StudioDelay/BbdDelay comments, UI strings (Help "a 1176"→generic), test comments, AGENTS.md/dsp-invariants/ir-reverb-training (+C:\ path redacted), plugin/docs/{physical-stages-spec,delay-modes}.md→research/. Flagged: "Time Warp" param-name comments kept (UI label already "Sag"); staged R100 renames ×10 inherent to git mv.
- Phase 2 (worker, 5h budget) DISPATCHED with user decisions: MIT notices file + Yonie namespace rename; 6 brand presets renamed (filenames+embedded, never corrupt); SYN20→testamp fixtures (+em240→goldfoil default, a2-* inspect); completed tickets scrubbed; README origin lines + release-notes scrubbed (OSS credits keep); testbed scrubbed (scenarios.json/SelfTests/Scenarios/outboard-neve.jpg); phase-1-flagged residuals default-included (MC-2 mentions, Valhalla comments, rhpfelectronics, Gates/Telos URLs, dangling tape-echo paths, tonestack-models brand dirs+regen verify, EMT 140 in AGENTS, Opto2A test names, twoAClip/tau670/p670/compRelease670 identifiers). KEEP list honored.
- Queue after phase 2: Wave 6 (Sheen→Opto, HiFi→FET, Opto→Opto Tape; specs spc-1796594230299-92242 + spc-1796594377242-99283) → final Windows rebuild → ear-check → closeout (commit → history rewrite → verify → gitea push; GitHub unreachable from this box).
- SESSION NOTE: parent session suffered a stuck no-op-bash loop (harness-level; user instructed to ignore); workers unaffected (detached). User decisions all captured in specs.

## Session update 2026-12-06 ~23:50Z (Scrub COMPLETE → Wave 6 dispatched)
- Scrub phase 2 COMPLETE (worker 9e8a67eb; report …/9e8a67eb…_worker_output.md): THIRD-PARTY-NOTICES.md root (MIT block verbatim); Yonie→wetverbbuf; 6 presets renamed (Bass Drive/Fullstack/Jazz Spread/Blues Drive/Boutique Crunch/Pitch Shift, ids kept, FactoryPresetTest green); SYN20→testamp-*, em240→goldfoil-plate-5s.wav; all 10 complete/ tickets + README + release notes scrubbed (OSS credits kept); testbed genericized end-to-end (scenarios.json/img renames/Scenarios/SelfTests/TileShot lockstep); Sag rename w/ dual-key state fallback (ProcessorState.cpp ~:1037); identifiers twoAClip→optoSoftClip, tau670→tauVariMu, p670→pVariMu, compRelease670→compReleaseVariMu, is670→isVariMu; valhalla tracked=0 repo-wide; H949/SDE-3000/adapted-from residuals also zeroed. Suite 1260/1260, build clean (incl. UiTestbed/TileShot/PresetTool), regen byte-identical, 8799 untouched. ALL SCRUB SPECS MET (…70613, …8505, …92612, …84028).
- Phase-2 flagged decisions pending user: (a) preset toneJson embedded brand metadata (Ampeg SVT/Marshall 1962/etc in all 8 presets — scrubbing risks tone-fetch breakage); (b) EMT 140 user-visible UI strings ("tuned to a real EMT 140 plate"); (c) a2-* fixtures (metadata = amp captures PRS/Marshall, not LA-2A); (d) TileShot nam goldens stale (human re-approval); (e) THIRD-PARTY-NOTICES.md not wired into installers.
- Pre-existing UiSelfTests failures at HEAD: DragScroller menu-count 38/179 (Uni-Mod leaf count) — NOT ours.
- WAVE 6 DISPATCHED (worker, 5h): mode 4 HiFi→"FET" (generic FET law in-loop, downward-only, hot-signal gates), mode 11 Sheen→"Opto" (generic optical law in-loop; Sheen quantise+crosstalk retired from this mode, kept for LoFi), mode 18→"Opto Tape" (detector verbatim + wet-side tape stack at Tape strengths, stability pins). Generic compressor ONLY (user: not MC-2 engine). Verification: 190-pair musical matrix ≥0.05, dirt ladder monotonic incl. new modes, stability pins, CPU band, gallery → dist-win/earcheck/wave6-modes/.
- Queue after wave 6: final Windows rebuild (skill; new build dir; never kill 349329) → user ear-check → closeout (commit → authorized history rewrite filter-repo → verify → gitea force-push; GitHub unreachable).

## Session update 2026-12-06 ~16:35 local (Wave 6 COMPLETE → final rebuild)
- Wave 6 COMPLETE (worker b77f547b; report …/b77f547b…_worker_output.md; specs …92242 + …99283 MET). Mode 4 HiFi→FET (generic FET law in-loop, detents 12/0.09/60 measured-swept for FET↔Opto ≥0.15), mode 11 Sheen→Opto (generic optical cell verbatim, quantise/crosstalk/gloss retired from 11 only, LoFi keeps them), mode 18→Opto Tape (detector verbatim + wet-side tape stack at Tape strengths, distinct wow offsets 0.13/0.29/0.41, stability+wet-side-only pins). Suite 1261/1261 (pins −2/+4 documented). Musical matrix all ≥0.05 (MIN LoFi↔Opto 0.0876; Digital family MIN 0.1859; FET↔Opto 0.2024, Opto↔OptoTape 0.2549). Dirt ladder monotonic: Digital 0 < OptoTape 0.00013 < Crystal 0.00039 < Opto 0.00053 < FET 0.00090 < Bloom 0.00111 < Analog 0.00791 < Squash 0.00982 < Tape 0.01459. CPU in band (FET 55.22, Opto 39.25, OptoTape 96.49 µs/1k; worst pre-existing Worn 96.64). Gallery dist-win/earcheck/wave6-modes/ (04-fet, 11-opto, 18-opto-tape + 3 ctx sustained-440, 7.5s peak 0.708) served 200.
- Wave-6 flags (awareness, not blockers): (1) wow-offset seeding only on prepare/reset — live mid-session mode switch shares Tape↔OptoTape wow trajectory briefly (pre-existing tape-family property; re-seed rejected = transport click); (2) Worn dropped from ladder harness chain (no-reset basis 0.01414 vs Tape 0.01459 fails ×1.05; separation pinned by WornTapeDiffersFromTapeAtZeroDuck); (3) CASE-A pure-sine LoFi↔Opto 0.037 sub-floor = stimulus physics (gated CASE B passes); (4) scout artifact uuid typo in brief (worker found real file); (5) stale lens blocker kSigOptoWarmthK (constant exists StudioDelay.h:411, full rebuild green).
- FINAL WINDOWS REBUILD dispatched (worker, skill generate-windows-build-and-host-via-lan): fresh dist-win/TONE3000-win-<ts>/, taskset -c 0-11 -j12 workaround for script's hardcoded nproc=32, preserve dist-win/earcheck/ galleries, listener PID 349329 untouched, curl-verified exe link.
- Queue after rebuild lands: report exe URL → user ear-check (gallery + DAW) → closeout (commit → authorized filter-repo history rewrite → verify → gitea force-push; openwiki update; lessons incl. -j12 rule).

## Session update 2026-12-06 ~16:40 local (FINAL BUILD delivered → awaiting ear-check)
- Final Windows rebuild COMPLETE (worker 46c8477a; report …/46c8477a…_worker_output.md): TONE3000-win-20261206-163332, exe http://kubuntu-desk.local:8799/TONE3000-win-20261206-163332/TONE3000.exe (IP fallback 192.168.50.114), 43,488,396 bytes, md5 172df74bf14c6138a8ddf19d0d929cd3, PE32+ x86-64, curl 200 proven on live URL; listener PID 349329 untouched, earcheck wave4+wave6 galleries 200; taskset -c 0-11 + timeout 3600 honored (-j12 rule); HEAD 4854689 unchanged, dirty 167 entries same before/after; flags: unsigned exe (SmartScreen warning possible, T3K_SIGN off per prior builds), pre-existing JUCE alignment note, pre-existing scrub renames staged in index (predates build).
- BALL IN USER COURT: ear-check the exe (all 6 waves: 20 modes incl. FET/Opto/Opto Tape, renames, global Duck, Stereo Offset, binding fix) + gallery WAVs at /earcheck/wave6-modes/. On user go → CLOSEOUT: session-closeout skill = commit all waves → authorized filter-repo history rewrite (spc-1796594517528-32060; token subjects 027d3d3/ab448b0/0328f24 + 4 de-brand meta-commits; force-push AFTER verify) → verify grep-zero-all-history + suite green → push gitea-local:Jamborinski/tone3000-plugin-effects.git (GitHub unreachable, deferred) + openwiki update + sessions-lessons-learned (record: win-standalone.sh hardcoded -j32 → taskset workaround; report-artifact truncation → verify via session.jsonl; 27b model incident rules).
- Parked rulings still awaiting user (none blocking closeout unless user wants them in): preset toneJson brand metadata, EMT 140 UI strings, a2-* fixtures, stale TileShot goldens (human re-approval), THIRD-PARTY-NOTICES.md into installers.

## Session update 2026-12-06 ~17:07 local (ear-check pass: compressor-voice strengthening dispatched)
- User ear-checked TONE3000-win-20261206-163332 and gave three tuning asks, all folded into ONE tuning pass (worker 4569a8aa-ea13-487c-a6a7-6dbb6a712893, 3h, two steers queued):
  1. (m01920) "the fet effect on the fet delay could be stronger" → mode 4 FET detents swept stronger (threshold/ratio/release; published 4/0.126/120 gave FET↔Opto 0.1072 < 0.15 floor, current 12/0.09/60 → 0.2024).
  2. (m01928) "same with the opto ones" → modes 11+18 shared optical detector (kSigOpto*, condition mode==11||mode==18) strengthened; Wave-6 "detector verbatim" fence SUPERSEDED by user request; pins retuned with rationale.
  3. (m01936) "also adding a little extra color for the fet/opto to further differentiate them would be nice" → FET = fast/edgy/mid-forward; Opto = smooth/silky warmth (audible opposite).
  4. (m01944) "same coloring for opto tape was well" → mode 18 ALSO colored via enriched wet-side tape core; Wave-6 identity fences hold (no dropouts/chrome/grain/10× bed = modes 10/12/6 ownership).
- Specs: spc-1796605275219-71039 (FET strength), spc-1796605295642-70881 (Opto+OptoTape strength), spc-1796605337915-83140 (FET/Opto color), spc-1796605391651-72789 (OptoTape color).
- Fences re-verified in one JOINT sweep (detector strength + all colors + detents together): 190-pair musical matrix ≥0.05 all pairs + family floors ≥0.15; dirt ladder {0,18,15,11,4,7,16,6,5} strict ×1.05 (tight rungs: OptoTape 0.00013→Crystal 0.00039 ~2.8× headroom; FET 0.00090→Bloom 0.00111 thin — Bloom has headroom to Analog 0.00791); quiet-signal unity EXACT (detector n≤1→gr=1; BiquadNoon mode-4 bare corner −3.10 dB retune documented); OptoTapeTapeStackIsWetSideOnly dry maxdiff 0; OptoTapeLoopStaysStableAtMaxFb; TapeSaturationIsUnityAtSmallSignal; CPU band ~0.1µs/sample (FET 55.22, Opto 39.25, OptoTape 96.49 near worst WornTape 96.64); suite green; pins retuned documented only.
- Gallery target: dist-win/earcheck/compressor-strength/ = 04-fet.wav, 11-opto.wav, 18-opto-tape.wav + ctx-{fet,opto,opto-tape}-sustained-440.wav (fresh dir; wave6-modes/ preserved for A/B; served /earcheck/compressor-strength/).
- After worker lands: verify report → final rebuild (new build dir, listener 349329 untouched, taskset -c 0-11) → user ear-check → closeout (commit → authorized filter-repo history rewrite → verify → gitea force-push; openwiki + lessons).

## Session update 2026-12-06 ~18:00 local (compressor-strength pass COMPLETE → rebuild)
- Tuning pass COMPLETE (worker 4569a8aa; report …/4569a8aa…_worker_output.md; ALL 5 specs met: …71039 FET strength, …70881 Opto/OptoTape strength, …83140 FET/Opto color, …72789 OptoTape color, …67051 OptoTape-distinct-from-Tape).
- Detents: kSigFetThreshold 0.09→0.06, kSigFetReleaseMs 60→120, kSigFetColorK=3.25 (new, odd-order tanh edge = fast/edgy + ladder ballast); kSigOptoDepth 0.3→0.5 (0.6 failed family floor), kSigOptoReleaseMs 300→450, kSigOptoWarmthK 0.15→0.18; kSigOptoTapeCoreGain=1.7 (own knee vs Tape 1.25 = different realised colour), kSigOptoTapeWarmthK=0.12 (silky whisper). Untouched: kSigFetRatio 12 (<0.3dB ceiling-limited), kSigFetSlowAtkMs 10, kSigOptoThreshold 0.12. Winner set f2 = strongest with NO neighbor retunes.
- Strength: FET hot −11.41→−14.18 dB, Opto −7.60→−10.48, OptoTape −8.06→−10.92. Tape(5)↔18 0.2996→0.3960 (user's distinctness ask, measured). FET↔Opto 0.2024→0.2388. 190-pair min 0.0925, family min 0.1859. Ladder 0.00000<0.00032<0.00039<0.00044<0.00061<0.00111<0.00791<0.00982<0.01459 margins 1.22/1.13/1.39/1.82×. Suite 1262/1262 (+CompressorVoicesStayStableAtMaxFb +CompressorStrengthGalleryWavs bench).
- Flags: quietGain 0.99338 (−0.058 dB wet tanh cubic; detector gate exact, within pin bound, precedent mode-11 whisper 1.00250); mode-18 CPU 96.49→103.74 µs/1k (+7.6%, print-only harness, no pin); FET CPU 98.90 in band (parity Tape 99.06); chord-pump spread tradeoff (burst swell unambiguously stronger). Fallback lever if FET edge too limiting: kSigFetColorK→3.0 (f1 all-fences-OK, one-constant change).
- Gallery LIVE: dist-win/earcheck/compressor-strength/ (04-fet, 11-opto, 18-opto-tape + 3 ctx sustained-440; wave6-modes byte-untouched; curl 200; listener 349329 untouched).
- REBUILD dispatched (worker, skill win-standalone; taskset -c 0-11; galleries preserved; no commits) → new exe URL → user ear-check → closeout (commit → authorized filter-repo rewrite → verify → gitea force-push; openwiki; lessons).

## Session update 2026-12-06 ~17:30 local (rebuild #5 delivered — awaiting user ear-check)
- FINAL Windows rebuild COMPLETE (worker a45cd0d2; report …/a45cd0d2…_worker_output.md): TONE3000-win-20261206-172503, exe http://kubuntu-desk.local:8799/TONE3000-win-20261206-172503/TONE3000.exe (IP fallback 192.168.50.114), 41.5 MB, md5 3901693c871f3b7e9b7e5cdcf684c629, PE32+ x86-64 GUI, curl 200 proven on exact URL. Incremental taskset -c 0-11 + timeout 3600, log /tmp/win-build-4854689.log, ~18s (only retuned TUs recompiled).
- Listener PID 349329 untouched (up 9h07m, pid file match). All three galleries 200 (wave4-modes/, wave6-modes/, compressor-strength/). Git sanity: HEAD 4854689, dirty 167, 18 staged scrub renames intact, no commits/stash/index changes. Flags: unsigned exe (SmartScreen; T3K_SIGN off); pre-existing -Wsign-conversion decay_compiler_xl.hpp:114.
- NEXT: user ear-check (gallery A/B + exe). On go → closeout via session-closeout skill: commit all waves → authorized filter-repo history rewrite (spc-1796594517528-32060) → verify grep-zero-all-history + suite → gitea force-push (gitea-local:Jamborinski/tone3000-plugin-effects.git; GitHub unreachable/deferred) + openwiki update + sessions-lessons-learned. Parked rulings still open (preset toneJson metadata, EMT 140 UI strings, a2-* fixtures, TileShot goldens, installer notices).

## Session update 2026-12-06 ~17:55 local (ear-check round 2 → makeup/depth pass + rebuild dispatched)
- User listened to build TONE3000-win-20261206-172503. Verdict: "fet definately sounds right but the repeats volume wise are getting squashed a bit so it needs a slight volume compensation, opto still isnt really compressing much for either mode and once it starts compressing on repeats it will also need a slight volume bump to them".
- Specs: spc (FET repeat compensation — character locked, program-dependent makeup outside loop), spc (Opto deepening 11+18 beyond depth 0.5/thr 0.12/rel 450), spc (Opto repeat bump).
- Worker dispatched (fet/opto makeup+depth, 4h): Job1 FET makeup (detents FROZEN — validated; measure echo-N squash vs Digital/Bloom, smallest program-dependent wet-side compensation; quiet unity + stability pins hard); Job2 Opto deepening (depth 0.6 previously floor-failed at 0.164 pre-compensation — re-measure after Job1; levers depth/threshold/knee/release, sweep table, R7 realised-dB rule); Job3 Opto repeat bump (same makeup design rules). Cross: pins+rationale, matrix ≥0.05/family ≥0.15, ladder ×1.05, identity fences (Tape↔18 ≥~0.396), suite green, gallery → dist-win/earcheck/compressor-strength-v2/. PHASE 2: Windows rebuild via skill (taskset -c 0-11, listener 349329 untouched, galleries preserved, no commits) → exe URL in report.

## Session update 2026-12-06 ~18:35 local (Wave-7 ear pass COMPLETE → exe 181930 shipped)
- Wave-7 COMPLETE (worker 1f522385; report …/1f522385…_worker_output.md; all 3 specs met: …39047 FET compensation, …67949 Opto deepening, …57003 Opto bump). Mechanism: engagement-memory makeup — (1−g) on fast-follow/slow-release envelope (fetMkEnv_/optoMkEnv_), wet-side wet*=(1+k·env) AFTER colour stages, OUT of loop; output-time-only makeup measured-failed (echo-1 only). Quiet exact (gated env==0 → x·1.0f==x), stability bit-identical.
- Detents: kSigFetMakeupK=0.6/kSigFetMakeupRelMs=2000 (StudioDelay.h:347,:355); kSigOptoReleaseMs 450→800 (:623); kSigOptoMakeupK=0.6/kSigOptoMakeupRelMs=2000 (:640,:642) MATCHED to FET (mandatory: asymmetric lifts fail pair — 0.6 alone 0.0993, 0.9/0.6 0.1436, matched 0.1797-0.2039).
- Results: FET echo lift +3.0…+1.6 dB across echoes 1-6 (−9.9→−6.9 dB rel Digital), hot −16.79→−13.39, still most-compressed voice; Opto pump deepens across train (echo6 −21.99 dB), early/late 0.435→0.607, ratio 7.62; depth/threshold levers FENCE-UNREACHABLE (sweep documented: rung-11 under Crystal + pair margins; stop-and-report honored).
- Fences: 190-pair min 0.0925 (BBD↔Analog), Digital family min FET↔Opto 0.1797 (19.8% margin), ladder 0<0.00031(18)<0.00039(15)<0.00043(11)<0.00061(4)<0.00111(7)<0.00791(16)<0.00981(6)<0.01459(5) strict ×1.05, stability bit-identical, quietGain unchanged 0.99338. Suite 1263/1263 (+CompressorMakeupLiftsHotWithoutTouchingQuiet studio_delay_tests.cpp:1541). CPU µs/sample: FET 0.0802, Opto 0.0419, OptoTape 0.1056, Digital 0.0298. Flags: Tape↔18 0.396→0.327 + Worn↔18 0.401→0.331 (repeat-lift convergence, tape constants frozen, 2.2× floor; 11↔18 0.2365); D↔Opto 0.457→0.380; FET early/late 0.668<0.8 intentional (rel 2000 chosen for margin).
- Gallery LIVE: dist-win/earcheck/compressor-strength-v2/ (04-fet, 11-opto, 18-opto-tape + 3 ctx sustained-440; all curl-200 peak 0.708; Wave7CompressorTuningGalleryWavs bench @studio_delay_audit_probe.cpp:1264, test-dsp.sh:188). Older galleries mtime-verified untouched.
- EXE: TONE3000-win-20261206-181930, http://kubuntu-desk.local:8799/TONE3000-win-20261206-181930/TONE3000.exe, 43,488,396 B, md5 31c05ac68f8226abeaa10d866a02ac96, curl-200. Listener 349329 untouched (10h+). HEAD 4854689 dirty 167, index 18 staged renames intact.
- NEXT: user ear-check (gallery v2 + exe). If OK → closeout (commit all waves → authorized filter-repo history rewrite spc-1796594517528-32060 → verify grep-zero-all-history + suite → gitea force-push gitea-local:Jamborinski/tone3000-plugin-effects.git; GitHub deferred) + openwiki + lessons. Single-constant sed levers documented in header comments if ear wants more/less. Parked rulings unchanged (preset toneJson metadata, EMT 140 UI, a2-* fixtures, goldens, installer notices).

## Session update 2026-12-06 ~18:45 local (USER GO → CLOSEOUT RUNNING)
- User invoked session-closeout skill = go-ahead for the full sequence incl. the pre-authorized history rewrite (spec spc-1796594517528-32060) and gitea force-push.
- Closeout worker 61df4ab8-69c6-4f25-934c-bb1daf266881 dispatched (6h, mission 40efb4f2): commit #1 (all waves+scrub, exclude STUDIO_DELAY_RECOVERY.md) → openwiki update (fallback: report if tools unavailable in child) → sessions-lessons-learned (repo .pi/agents.md + global) → commit #2 → HISTORY REWRITE (filter-repo, mappings strictly from phase-1 e2c2be42/phase-2 9e8a67eb/audit cb61255c reports; KEEP list incl. parked items; /tmp bundle backup; remotes saved/restored; verify grep-zero-all-history + suite 1263 + tree identity + commit-count) → radiance-infra sync → git push --force gitea refactor/repo-organization. Single final report; STOP-and-report on any failure, no improvised history changes.
- IF SESSION DIES MID-CLOSEOUT: check worker status FIRST (subagent status 61df4ab8); pre-rewrite bundle in /tmp/tone3000-pre-rewrite-*.bundle; pre-rewrite HEAD was 4854689 + new session commits.

## Session update 2026-12-06 ~19:15 local (CLOSEOUT IN FLIGHT — rewrite executed, verifying)
- Closeout worker 61df4ab8-69c6-4f25-934c-bb1daf266881 (6h budget, mission 40efb4f2, radiance/qwen4-sub200k): step-1 commits landed (415209fd scrub + 2afdb749 waves); backup bundle /tmp/tone3000-pre-rewrite-20261206-184957.bundle; git-filter-repo 2.47.0 pip-installed; BASELINE SUITE GREEN 1263/1263 (6 shards, logs /tmp/t3k-shard-9yAglg); REWRITE EXECUTED — post-rewrite per-token grep-zero verify in flight at /tmp/t3k-rewrite/verify-table.txt (9→37 DONE lines observed); listener 349329 confirmed alive.
- REMAINING: finish verify table (0 hits/token expected; non-zero → report don't panic-fix), post-rewrite suite rerun (1263), tree identity (HEAD^{tree}), commit-count, re-add remotes, push --force gitea refactor/repo-organization, ls-remote SHA proof, radiance sync, final report.
- If session dies mid-closeout: check worker status FIRST (subagent action:status id 61df4ab8…), then git log/status in repo, then /tmp/t3k-rewrite/verify-table.txt; do NOT re-run filter-repo (rewrite is one-shot per invocation; bundle = rollback).
- research/ GITIGNORE issue flagged to user (steer request 00656856 delivered): phase-1/2 doc moves to research/ are untracked (gitignore /research/*) → doc moves commit as deletions; inbound refs point at paths a fresh clone lacks. USER RULING PENDING: un-ignore research/ vs restore docs vs leave.

## Session update 2026-12-06 ~20:10 local (CLOSEOUT 5/6 DONE — openwiki update is the last step)
- Closeout worker 61df4ab8 FINAL REPORT received (artifact …/61df4ab8…_worker_output.md): commits C1 8c90fc4→77284688 (scrub) + C2 310233c→4d4b098d (waves 0-7, 133 files); tree clean (3 intentional untracked: STUDIO_DELAY_RECOVERY.md, dist-earcheck/, wave6bin). Lessons recorded: ./.pi/lessons.md ×4 + ~/.pi/agents.md ×3 (.pi gitignored → never committed, per convention). Rewrite: 3 filter-repo passes, final base 8210c1f8, 789/789 + main 82/82 preserved, tags rewritten, tree identity HEAD^{tree}==T2 976fbb7d ✓; verify core-set ZERO, non-zeros classified (SKIP/KEEP/filename/message/surgical residuals); post-rewrite suite 1263/1263 6 shards rc=0; radiance-infra sync rc=0 (4de5a38..77e8276 both remotes); PUSH --force gitea DONE: +4854689e...4d4b098d, fetch --prune, ls-remote == 4d4b098d ✓. Rewrite spec spc-1796594517528-32060 MET.
- F1 OPENWIKI SKIPPED (child had no openwiki_* tools) → PARENT running the update now (openwiki_begin mode=update; check/kill stale openwiki/.run.json first per AGENTS.md), then commit #2 (openwiki payload) + fast-forward push gitea. Wiki still carries stale claims (17-mode era) + token residuals (analyzed/valhalla/duskverb/yonie in openwiki/.claims+pages) — regeneration replaces them.
- F2 user decision pending: research/ gitignored → 3 doc moves committed as pure deletions; replacements untracked; inbound refs (AGENTS.md:120, dsp-invariants.md:7,90, ChainBlock.h:411, Delay.h, EffectTile, effect_tests, reverb-modes.md) point at paths a fresh clone lacks → un-ignore research/ vs restore docs vs leave.
- F3 user decision pending: gitea has NO main branch and NO tags locally→remote; only refactor/repo-organization branch push was authorized. main b6bd8d18 + tags ac44695f/e82cc541 rewritten locally. Push them?
- F4: wave6bin stray ELF + dist-earcheck/ + recovery log left untracked. F5: pass-1/2 intermediate states only in reflog/bundle.
- Listener 349329 alive 11h+ never touched. GitHub/origin: not pushed, URL restored, deferred.

## Session FINAL 2026-12-06 ~20:20 local (CLOSEOUT COMPLETE — all 6 closeout steps done)
- Step 6 done: openwiki update run 2e8d6c2f-f099-4047-861c-0fbab95df76d (parent-executed; worker had no openwiki tools) — 8 pages reconciled (studio-delay 20-mode reality, effects-invariants compressor-voice contracts, dsp-test-suite 1263+arc, windows-release taskset/8799/galleries, node-view KnobSpecs single-source, presets-persistence renames+dual-key, studio-compressor SC*/sag, quickstart counts+rewrite state); decisions: ~27 claims confirmed, ~19 retracted/replaced, ~25 new claims added; openwiki_finish clean.
- Commit c94b961c "openwiki: reconcile audit-program pages" (18 files, +604/-350) PUSHED gitea 4d4b098d..c94b961c, ls-remote verified. Branch tip = c94b961c.
- LESSON: openwiki evidence resources must be TRACKED repo paths (dist-win/* rejected — gitignored); claim IDs must come from inspect_page_claims (fabricated/truncated IDs rejected); flagged claims require an explicit confirm/retract decision each (retractedClaimIds array can't be omitted); retracted claims' replacements must be self-contained.
- WIKI RESIDUALS (documented, not blocking): (A) rename-history mentions in new claims (presets "was syn20-*"/em240, dsp-test-suite LoadEm240RefIr) — intentional history, reintroduces 2 tokens into wiki text; (B) stale prose sections in regenerated pages beyond claim scope (studio-compressor analyzed/DuskFilters body, effects-invariants 1176/LA-2A/twoAClip body lines, dsp-test-suite 1176); (C) untouched stale pages/claims from earlier sessions (rack-delay SDE-3000×4+yonie, nam-amp-tone Matchless+analyzed, systems/index SDE-3000, ui/page.json 1176/Fairchild, rack-reverb.json Yonie=MIT attribution KEEP). Options: 2nd openwiki update run over ~5 pages / surgical sed / defer to next organic run. USER DECISION PENDING.
- FINAL STATE: repo /home/jamborinski/dev/git/tone3000-plugin-effects, branch refactor/repo-organization, tip c94b961c (rewritten history: base 8210c1f8, scrub 77284688, waves 4d4b098d, openwiki c94b961c), 789+1 commits, scrub tokens zero in code/history (wiki residuals above), suite 1263/1263, gitea pushed+verified, GitHub deferred (unreachable), backup bundle /tmp/tone3000-pre-rewrite-20261206-184957.bundle, listener 349329 up (never touched), galleries live (wave4/wave6/compressor-strength/compressor-strength-v2), latest exe TONE3000-win-20261206-181930.
- PENDING USER DECISIONS: F2 research/ gitignore gap (doc moves=deletions, inbound refs point at untracked paths); F3 gitea main+tags not pushed (only branch authorized); wiki residual handling (A/B/C above); parked rulings (preset toneJson brand metadata, EMT 140 UI strings, a2-* fixtures, stale TileShot goldens, THIRD-PARTY-NOTICES.md in installers); possible further ear tuning (levers documented; FET soften kSigFetColorK→3.0 fallback).
- The Studio Delay audit program (user's original ask: "modes don't change much — audit them") is COMPLETE end-to-end: 17→20 verified-distinct modes, every knob functional per-mode, per-mode signature DSP, compressor voices, global Duck, renames, audio fixes, scrub, history rewrite, wiki reconciled, delivered.

## Session update 2026-12-06 ~20:25 local (user decisions → final actions)
- F2 ACCEPTED: research/ docs stay on disk only (gitignored); fresh-clone gap acknowledged, no un-ignore/restore.
- F3: main pushed to gitea (user: "push main for F3 too"); tags NOT requested — left local.
- Wiki: user chose FULL INIT REGENERATION ("do a wiki init to rewrite it for tone 3000") over patching residuals → openwiki/ wiped (committed at c94b961c, recoverable), openwiki_begin(mode=init) starting. NOTE: overrides AGENTS.md init-for-new-wiki-only default per explicit user instruction.
- EMT 140 → "140 plate" family rename APPROVED (UI strings + code comments + docs; test IR paths research/ir-refs/EMT140/ + fixture load refs untouched = gitignored local data) → worker dispatched with rebuild+host+push.
- Tuning: user says good for now (#5) — no further ear rounds unless they report.

## OpenWiki full regeneration — COMPLETE (2026-12-06 ~20:50 local)
- Run b07635d5 (INIT, user-authorized): 28/28 pages written + claims submitted; openwiki_finish complete.
- Post-finish brand sweep: 3 pages re-stated vendor names (presets rename table, rack-delay SDE-3000 mention, nam-amp-tone Dumble/Fender dirs) → sanitized (md + .claims JSON); grep-zero across openwiki/ except 2 sanctioned yonie MIT-attribution policy lines.
- EMT worker 3d160541 landed green: 2ee475ee pushed, suite 1263/1263, build TONE3000-win-20261206-202429 hosted.
