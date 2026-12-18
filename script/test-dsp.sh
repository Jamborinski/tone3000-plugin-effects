#!/usr/bin/env bash
# Build and run the DSP test suite (test/src/dsp_tests.cpp) locally.
#
# One script, documented tiers, no tribal knowledge (2026-12-05 wave).
#
# MODES:
#   ./script/test-dsp.sh                       DEFAULT: the full functional suite
#                                              MINUS the BENCHMARK and KNOWN-BAD
#                                              tier lists below. Expect EXACTLY
#                                              0 failures (green baseline); any
#                                              failure is instantly meaningful.
#                                              SHARDED by default (2026-12-05
#                                              shard wave): N parallel DspTests
#                                              processes over static unit
#                                              shards — suites or individual
#                                              tests (SHARD_PLAN below). --jobs N
#                                              controls the shard count (auto =
#                                              6; 1 = sequential). Only this mode
#                                              shards — every other mode is
#                                              targeted and stays sequential.
#   ./script/test-dsp.sh --quick 'UniMod*' ... QUICK: free-form gtest patterns
#                                              (the affected suites workers run
#                                              by hand) minus both tier lists,
#                                              PLUS the AllParamsSweep row in
#                                              REPORT-ONLY mode while that test
#                                              sits in KNOWN_BAD_TESTS below
#                                              ("sweep report-only until fix
#                                              wave greens it"). The exit code
#                                              reflects the named suites only.
#                                              Tier membership is the single
#                                              source of truth: when the fix
#                                              wave removes the sweep from
#                                              KNOWN_BAD_TESTS, --quick starts
#                                              gating it automatically.
#   ./script/test-dsp.sh --bench               BENCHMARK: only the opt-in
#                                              perf-budget / CPU-bench /
#                                              diagnostic-harness tests below.
#                                              May be slow; diagnostics only.
#   ./script/test-dsp.sh --known-bad           KNOWN-BAD: only the quarantined
#                                              legacy tests (fix-wave tool).
#                                              The tier is EMPTY as of the
#                                              2026-12-05 fix wave: the mode
#                                              reports "tier empty" and exits
#                                              0 (a NONZERO exit was expected
#                                              while quarantined tests sat
#                                              in the list).
#   ./script/test-dsp.sh --all-extra           Both extra tiers together.
#   ./script/test-dsp.sh 'DelayTest.*'         Free-form gtest filter
#                                              passthrough, exactly as before
#                                              (a leading arg starting with '--'
#                                              that is not a mode above is an
#                                              error; anything else is the
#                                              filter).
#
# gtest filter semantics used here: '-A:B' excludes A and B (negative-only);
# 'A:B' runs only A and B (positive-only).
#
# SILENT-0 TRAP GUARDS (see openwiki/build-and-ops/dsp-test-suite.md): gtest
# exits 0 when a filter matches nothing. Every mode (1) pre-counts the tests
# its composed filter selects via --gtest_list_tests and fails on 0, and
# (2) parses the run log for "Running 0 tests" and fails loudly.
#
# ENV:
#   T3K_TEST_BUILD_DIR     build directory (default: build). Use your own dir
#                          (e.g. build-quarantine) when other waves are running.
#   T3K_TEST_DIAGNOSTICS=1 verbose diagnostic tables inside default-run tests
#                          (e.g. AmpHeadToneReport's per-band sweep tables);
#                          guards are asserted regardless.
#
# TIER LISTS: one entry per test (PER-TEST granularity on purpose — the fix
# wave moves each greened test back individually). Keep the reason comments.

set -euo pipefail
cd "$(dirname "$0")/.."

BUILD_DIR="${T3K_TEST_BUILD_DIR:-build}"

# ---------------------------------------------------------------------------
# KNOWN-BAD tier: legacy-law tests that ALWAYS fail against the current
# engines (quarantined 2026-12-05). The default run excludes these so the
# baseline is green; --known-bad runs them on demand.
#
# EMPTY as of the fix wave (2026-12-05, task #32): all seven quarantined
# tests were greened and returned -- the aggregate sweep became 21 per-kind
# SweepKind*EveryParamIsLive tests (default tier), PlateComb/PlateFamily
# were re-pinned/re-pointed at the in-repo captures, and the ReverbQuality
# + SpringCompare laws were re-derived against research/ir-refs. The tier
# mechanism is RETAINED (one entry per test, reason comments) for the next
# quarantine; --known-bad on an empty tier reports and exits 0.
# ---------------------------------------------------------------------------
KNOWN_BAD_TESTS=()

# ---------------------------------------------------------------------------
# BENCHMARK tier: opt-in performance budgets, informational timing, and pure
# diagnostic/artifact harnesses (no meaningful assertions). Moved out of the
# default run 2026-12-05 so default = functional guards only (43 tests after
# the shard wave's two moves: the IrBlockSize 3x relative timing guard and
# RetroReverbTest.CalibrateReferencePresets — profiler-measured flake/diagnostic
# costs; default tier drops to 1127). --bench runs these; they stay available
# as diagnostics.
# ---------------------------------------------------------------------------
BENCHMARK_TESTS=(
  # --- CPU / perf budgets (hardware-calibrated ceilings; flake under load) ---
  # Convolver RT-budget gates on external /mnt/c IRs (often SKIP here).
  "ReverbCeiling.ConvolverCost_6sFatPlate"
  "ReverbCeiling.ConvolverCost_5sSmallWooden"
  # Six-mode CPU baseline print (no assertions).
  "ReverbCeiling.ModeCpuBaseline_AllSix"
  # Per-mode CPU ceilings: kReverbCeilingUs 90us avg / kSpringCeilingUs 180us
  # / kConvSpikeUs 410us max.
  "ReverbCeiling.ModeCpuGuard"
  # RackReverb 21-mode CPU baseline + ceilings (audit B8, 2026-12-09; same
  # cap policy as ModeCpuGuard above).
  "ReverbCeiling.RackReverbModeCpuBaseline"
  "ReverbCeiling.RackReverbModeCpuGuard"
  # SpringReverb 4-mode CPU baseline + ceilings (mode-selector feature,
  # 2026-12-11; worst-case config per mode law, same cap policy).
  "ReverbCeiling.SpringReverbModeCpuBaseline"
  "ReverbCeiling.SpringReverbModeCpuGuard"
  # OceanReverb 4-mode CPU baseline + ceilings (mode axis M1 wave,
  # 2026-12-12; worst-case config per mode law size=1/feedback=1/damping=0,
  # same cap policy: kOceanReverbCeilingUs 250us avg / kOceanReverbSpikeUs
  # 1100us max -- kept: no mode's worst avg exceeds the 83us keep-threshold).
  "ReverbCeiling.OceanReverbModeCpuBaseline"
  "ReverbCeiling.OceanReverbModeCpuGuard"
  # StudioReverb 25-voice CPU baseline + ceiling (WAVE 0 of the
  # StudioReverb CPU-optimization campaign, 2026-12-16; default Params per
  # voice, median-of-3-passes protocol -- this box is bimodal run-to-run;
  # same cap policy: kStudioReverbVoiceCeilingUs 325us = 3x worst voice).
  "ReverbCeiling.StudioReverbVoiceCpuBaseline"
  "ReverbCeiling.StudioReverbVoiceCpuGuard"
  # StudioCompressor 8-mode x 3-latency-mode CPU baseline + per-family
  # ceilings (WAVE 0 of the StudioCompressor CPU-optimization campaign,
  # 2026-12-16; default Params per config, 440 Hz sine stimulus, engine-level
  # in-place blk128 protocol run twice -- the SECOND run guarded; same cap
  # policy: 3x worst per latency family -- kStudioCompCeilingNoneUs 150us /
  # StanUs 140us / HqUs 285us, worst family member OPTO in all three).
  "StudioCompCeiling.CpuBaselineMatrix"
  "StudioCompCeiling.CpuGuardPerLatencyFamily"
  # C-1 Chorus 2-mode CPU baseline + per-mode ceiling (C-1 wave; default
  # Params per mode, 440 Hz sine stimulus, engine-level in-place blk128
  # protocol run twice -- the SECOND run guarded; cap policy: 3x measured
  # worst -- kC1ChorusCeilingUs in c1_chorus_ceiling_tests.cpp was the 0.0
  # placeholder until the first measured run; pinned 13.5us 2026-12-17 from
  # medians Chorus 4.42 / Vibrato 4.29 us).
  "C1ChorusCeiling.CpuBaselinePerMode"
  "C1ChorusCeiling.CpuGuardPerMode"
  # Long-kernel per-call cost caps (avg<=2000us, max<18000us @48k).
  "BudgetConvolverCost.FlatPerBlockCostLongKernel"
  # Plate CPU class guards (<=80us and <=130us per block).
  "PlateTexture.CpuWithinBaselineClass"
  "PlateTexture.R2_CpuWithSharedModOn"
  # Bench tables only (SUCCEED()).
  "PlateCombCpu.BenchTables"
  "PlateCap.CpuAtDecayPoints"
  # --- Informational timing (no timing assertions; machine/load-dependent) ---
  # Parallel-path FUNCTIONAL coverage stays in the default run via the
  # *ParallelMatchesSerialBitExact tests in multicore_tests.cpp.
  "MultiCoreTest.ReportsParallelSpeedup"
  "MultiCoreTest.ReportsOversampledSpeedup"
  # --- Relative-timing guard (2026-12-05 shard wave; SUPERSEDES the
  # quarantine wave's keep-in-default judgment call — /tmp/testprof-REPORT.md
  # measured it as the last timing-flake source in the default run) ---
  # The 3x relative timing guard is exactly the class that flakes under
  # parallel load; moving it out makes sharding safe by design.
  "IrBlockSizeTest.IrCpuDoesNotScaleWithPromisedMaxBlockSize"
  # 21.5 s SUCCEED()-only calibration table printer (zero assertions).
  "RetroReverbTest.CalibrateReferencePresets"
  # --- Diagnostic / artifact harnesses (no meaningful assertions) ---
  # UniMod drama probes: measurement tables; shipped thresholds live in the
  # asserted UniModDrama.* guards which stay in the default run.
  "UniModDramaProbe.NotchTrajectoryAtDefaults"
  "UniModDramaProbe.ThrobDepthAtDefaults"
  "UniModDramaProbe.LdrSwingAndWoBands"
  "UniModDramaProbe.PerStageContribution"
  "UniModDramaProbe.FeedbackLoopAudit"
  # Room/chamber/plate probe sweeps: zero assertions, pure table printers.
  "RoomProbe.WashApSweep"
  # Audit C4: RackReverb post-gain peak table at the codified calibration
  # stimulus (sustained stereo pink, 3 RMS levels); sanity EXPECTs only.
  # The asserted bound guard is RackReverb.PostGainPeakWithinBound (default).
  "RackReVerb.DumpC4PostGainPeaks"
  # Audit Wave E: regenerates the hi-fi-AA listen pairs in
  # research/rack-reverb-listen/ (AFTER + 48k files; the *_BEFORE files are
  # committed snapshots of the 639880dd renders). The asserted guards are
  # RackReverb.NearNyquistFoldSuppressedHiFi96k + VintagePathDigestBitIdentity.
  "RackReVerb.DumpHiFiAAListenPairs"
  "RoomProbe.WindowMap"
  "RoomProbe.LiftSweep"
  "RoomProbe.EarlyFieldSweep"
  "RoomProbe.WashRefFineLaw"
  "RoomProbe.ToneSweepAndCombo"
  "RoomProbe.WashRefSweep"
  "RoomProbe.RefAndDecaySweep"
  "ChamberProbe.W3_WashFracSweep"
  "ChamberProbe.W3_ToneLevers"
  "PlateProbe.CeilSweep"
  # Sonic-probe material renders (trivial sanity EXPECTs only).
  "StudioDelaySonicProbe.AnalyzeModes"
  # Empirical audit probe: 20-mode distinctness matrix + knob-liveness
  # matrix (table printers; sanity EXPECTs only) + the per-mode CPU timing
  # probe (machine-dependent numbers).
  "StudioDelayAuditProbe.ModeDistinctness"
  "StudioDelayAuditProbe.KnobLivenessMatrix"
  "StudioDelayAuditProbe.PerModeRenderCpu"
  # Wave-4 verification wave (spec spc-1796586735194-79967): the bright-
  # stimulus defaults matrix + the extreme sustained layer (table printers +
  # the 0.05 gates) + the ear-gallery WAV dumper (writes
  # dist-win/earcheck/wave4-modes/ for the LAN listen -- artifact dumper,
  # the RackReVerb.Dump* precedent; never touches the 8799 listener).
  "StudioDelayAuditProbe.BrightStimulusModeMatrix"
  "StudioDelayAuditProbe.ExtremeSustainedMatrix"
  "StudioDelayAuditProbe.EarGalleryWavs"
  # Wave-6 (compressor-character voices 4 FET / 11 Opto / 18 Opto Tape): the
  # musical-chords 190-pair matrix (the Wave-5 generator protocol; program
  # floor 0.05 + Digital-family floor 0.15 + focus-chain printer) + the wave6
  # gallery dumper (writes dist-win/earcheck/wave6-modes/ for the LAN listen
  # -- artifact dumper; never touches the 8799 listener).
  "StudioDelayAuditProbe.Wave6MusicalMatrix"
  "StudioDelayAuditProbe.Wave6GalleryWavs"
  # Strength pass (the ear-check: the FET/optical voices "could be stronger"):
  # the same six gallery files re-rendered on the strengthened engines into
  # dist-win/earcheck/compressor-strength/ -- a NEW dir; wave6-modes/ is the
  # user's A/B baseline and is never overwritten (artifact dumper; never
  # touches the 8799 listener).
  "StudioDelayAuditProbe.CompressorStrengthGalleryWavs"
  # Wave-7 tuning pass (the ear-check on the strength build -- FET repeat
  # compensation + Opto deepening + the repeat bumps): the same six gallery
  # files re-rendered on the tuned engines into
  # dist-win/earcheck/compressor-strength-v2/ -- a NEW dir;
  # compressor-strength/ is the strength-pass snapshot and is never
  # overwritten (artifact dumper; never touches the 8799 listener).
  "StudioDelayAuditProbe.Wave7CompressorTuningGalleryWavs"
  # RackReVerb artifact dumpers (deterministic renders + WAV writes; guards
  # ride along on demand — other research harnesses consume these artifacts).
  "RackReVerb.DumpModeIrs"
  "RackReVerb.DumpDarkTankSweeps"
  "RackReVerb.DumpModalBeepDemos"
  # R2 mod click/sharpness sweep + hunt tables (SUCCEED() only; the asserted
  # pins R2_ModChordClickHunt and R2_SharedModChorusesTheTailNotTheAttack
  # stay in the default run).
  "ReverbTest.R2_ModClickSharpnessSweep"
  "ReverbTest.R2_ModTransientHunt"
  "ReverbTest.R2_ModWriteTauSonicSweep"
  "ReverbTest.R2_ModVoicesSpikeSweep"
  "ReverbTest.R2_ModClickSpikeSweep"
  "ReverbTest.R2_ModTailClickSweep"
  "ReverbTest.R2_ModSonicSweep"
  "ReverbTest.R2_ModSonicProbe"
  # TEMP measurement tables (zero assertions).
  "TEMPMeasure.DecaySweep"
  "TEMPMeasure.DecaySweepCrest"
)

# The sweep special-cased by --quick is gone (fix wave 2026-12-05): the old
# aggregate AllParamsSweep.EveryEffectParamIsLive was quarantined and run
# report-only; its 21 per-kind replacements are default-tier tests that
# --quick gates automatically like any other test.

# ---------------------------------------------------------------------------
# DEFAULT-mode SHARDING: N parallel DspTests processes, each a positive
# unit-group filter minus both tier lists (the tier negatives inside each
# shard keep tier membership the single source of truth).
#
# PLAN UNITS: a SHARD_PLAN entry is a space-separated list of units; a unit is
# EITHER a suite name (packed whole, positive filter "Suite.*") OR a full
# "Suite.Test" test name (passed through verbatim). Suites whose post-split
# default-tier weight still exceeds a ~30 s bin target pack at TEST
# granularity (their individual tests are the shardable units) -- see
# SHARD_TEST_GRANULAR_SUITES; everything else packs at suite granularity.
#
# Packing: static greedy balance (LPT: longest unit into the lightest bin) of
# the measured post-split per-test weights into K=6 bins. The fix wave
# returned the all-params sweep as 21 per-kind SweepKind*EveryParamIsLive
# units; the sweep-split wave then split the one indivisible 202.5 s
# RackReverb unit (21 mode passes at full coverage) into 21 per-mode
# SweepKindRackReverbModeNNEveryParamIsLive TESTs (~10 s each, measured
# 2026-12-05 sweep-split wave: 21 tests / 208.9 s summed), which the packer
# distributes as individual units. The measured bin weights below predate the
# split (2026-12-05 fix wave: --jobs 1 sequential run, 1193 tests / 825.1 s
# summed / 301 units); bin 1 was re-packed against the new per-mode weights
# (default tier is now 1215 tests). Weights drift rarely -- refresh SHARD_PLAN
# (and the comments) when a suite/test is added/removed or the balance drifts.
# Staleness is
# auto-detected at TEST granularity: the plan's units are expanded against the
# binary's default-tier test list; any drift (missing/extra/duplicated
# coverage) falls back to --auto-pack (units sorted alphabetically -- granular
# suites expand to their individual tests -- dealt round-robin into the
# shards; balanced by count, not weight).
# ---------------------------------------------------------------------------
SHARD_K=6

# Suites packed at TEST granularity (post-split default-tier weight > ~30 s
# bin target, 2026-12-05 split wave): StudioCompProbeTest's mode-param table
# became 8 per-mode TESTs (~8 s each, suite still ~68 s whole) and the
# StudioReverbSweep grid is already 144 per-cell TESTs (~65 s whole). Their
# individual tests are the packer's units.
SHARD_TEST_GRANULAR_SUITES=(
  "StudioCompProbeTest"
  "AllVoicesBothSpaces/StudioReverbSweep"
  # Fix wave 2026-12-05: the all-params sweep rebirth split the one 359.5 s
  # aggregate into 21 per-kind SweepKind*EveryParamIsLive tests; they pack as
  # individual units, not as one whole suite.
  "AllParamsSweep"
)

SHARD_PLAN=(
  # shard 1: ~140.1 s, 14 unit(s) -- the sweep-split wave's RackReverb per-mode
  # units (LPT against the other bins' measured ~124.5 s loads; ~10 s each).
  # The old 202.5 s SweepKindRackReverbEveryParamIsLive aggregate is GONE --
  # split into 21 SweepKindRackReverbModeNNEveryParamIsLive TESTs (mode 0 also
  # carries the mode-axis sweep).
  "AllParamsSweep.SweepKindRackReverbMode00EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode02EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode03EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode05EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode08EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode09EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode10EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode11EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode12EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode13EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode14EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode16EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode18EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode19EveryParamIsLive"
  # shard 2: 134.4 s, 78 unit(s)
  "AllParamsSweep.SweepKindRackReverbMode07EveryParamIsLive SpringCompare.FullFamily AllParamsSweep.SweepKindRetroReverbEveryParamIsLive BbdChorusTest StudioCompProbeTest.ModeParamLiveInertTableOpto StudioCompProbeTest.ModeParamLiveInertTableDigital EqChainRateTest AllParamsSweep.SweepKindOceanReverbEveryParamIsLive VolumeChain StereoFoldTest AllParamsSweep.SweepKindTremoloEveryParamIsLive StateSize StudioReverbStateRestore FactoryPresetTest SwapFadeTest UniModVibrato AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/TiledRoomTight UniModTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/PlateLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/MediumRoomLush TunerMuteTest ChainLoadParamRestoreTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/78DigitalTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/DeepBlueDayTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/DeepBlueDayLush AutoOffsetTest ToneRefreshTest PadlessWavTest ChainLatency HostProgramTest IrCabinet AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/VintagePlateNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/LiveRoomNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/ReverseTapsNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/ReverseTapsLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearMediumNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearLargeLush BudgetConvolver AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/MediumRoomLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/TiledRoomTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/CathedralLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/HallTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/78DigitalLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/79ChamberNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/DeepBlueDayLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/DarkPlateLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/SmallRoomTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/80sGatedNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearLargeTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearMediumNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearHugeNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearMediumTight ChamberTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/LargeChamberLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/LiveRoomTight FetCompressorTest NoiseGateTest CompressorKnobScaleTest ConvDwellScale ConvTrimScaleTest DelayKnobScaleTest DelaySigScales EffectLatency EffectUiScales JuneChorusSweepTest JuneChorusTest LegacyParamIdsTest NodeModel PlateCombRef PresetFileTest PresetManagerTest StripGalleryParity StripKnob StripKnobPosition ThemePalette Volume Wave WidthKnobScale"
  # shard 3: 134.4 s, 57 unit(s)
  "AllParamsSweep.SweepKindRackReverbMode06EveryParamIsLive AllParamsSweep.SweepKindStudioDelayEveryParamIsLive DualMonoTest AllParamsSweep.SweepKindBbdDelayEveryParamIsLive BbdDelayTest AllParamsSweep.SweepKindRackDelayEveryParamIsLive AllParamsSweep.SweepKindTapeEchoEveryParamIsLive StudioCompProbeTest.ModeParamLiveInertTableFetBlue AllParamsSweep.SweepKindFetCompressorEveryParamIsLive SpringCompare.NoiseBurst UniModDrama ReverbMixParity StudioCompProbeTest.TimingParamsLiveOnTransients SpringCompare.ConvVsAlgo StudioCompLevelTest StudioReverbSpaceTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/AmbienceTight LocalLoadTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/PlateNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/BrightHallLush BlockClipboardTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/HallNormal MidiMapperTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/BlackHoleTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/79ChamberLush IrClassificationTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/DarkPlateLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/SmallRoomNormal StudioDelayTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/80sGatedLush Processor BudgetConvolverCost AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/GoldPlateLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/LiveRoomLush OceanReverbTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/ReverseTapsTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearLargeTight PlateKnobLaw TapeEchoDetuneTest TapeEchoToneTest TapeEchoSpringReturnTest TapeEchoModeTest TapeEchoWidthTest TapeEchoNoiseTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/MediumRoomTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/AmbienceTight ChainOversamplerTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/PlateTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/78DigitalTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/BlackHoleNormal PlateComb AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/SmallRoomLush PlateTexture AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/80sGatedTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearHugeLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearMediumLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/VintagePlateTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/GoldPlateTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/LiveRoomNormal StudioReverbVoiceTest DelayChainBlockTest JuneChorusPerVoiceTest"
  # shard 4: 134.4 s, 57 unit(s)
  "AllParamsSweep.SweepKindRackReverbMode17EveryParamIsLive AllParamsSweep.SweepKindStudioCompressorEveryParamIsLive StudioCompressorTest RackReVerb IrStereoTest StudioCompProbeTest.ModeParamLiveInertTableBus AllParamsSweep.SweepKindReverbEveryParamIsLive AllParamsSweep.SweepKindDelayEveryParamIsLive RackDelayTest OutGainTest AllParamsSweep.SweepKindWaveEveryParamIsLive IrBlockSizeTest AllParamsSweep.SweepKindOverdriveEveryParamIsLive SpringReverbTest ReverbQuality.TableBaseline_SixModes AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/AmbienceNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/TiledRoomNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/TiledRoomLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/BrightHallTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/CathedralNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/MediumRoomTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/78DigitalNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/78DigitalLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/79ChamberNormal StudioReverbVoiceMod AllParamsSweep.SweepKindVolumeEveryParamIsLive AmpPersistTest DelayTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/80sGatedTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/Surf63SpringLush TunerDetectorTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/VintagePlateTight IrTempFileTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/LargeChamberNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearMediumTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearHugeTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearMediumLush OverdriveTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/BrightHallTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/TiledRoomNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/AmbienceNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/HallNormal PlateCap AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/79ChamberLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/BlackHoleTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/DarkPlateNormal ChorusTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/80sGatedLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/Surf63SpringNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearSmallTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearLargeLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/VintagePlateLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/GoldPlateLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/LargeChamberNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/ReverseTapsLush JuneChorusStabilityTest JuneChorusWidthTest"
  # shard 5: 144.0 s (pre-phaser LPT estimate) + ~19 s phaser wave, 75 unit(s) --
  # the 2026-12-15 phaser wave appends the 7 Phaser engine suites +
  # SweepKindPhaserEveryParamIsLive + PhaserRateScale right after the vibrato
  # family (Phaser mirrors Vibrato). The 36-test Phaser* run measures ~19 s, so
  # shard 5 is now the critical path (balance is a wall-clock optimization only).
  # ChainRoundTrip (shard 6) already covers ChainRoundTrip.PhaserKnobs... via its
  # suite token; the PhaserKnobs test is NOT listed here (double-coverage trap).
  # The 2026-12-15 autowah wave appends the 7 AutoWah engine suites +
  # SweepKindAutoWahEveryParamIsLive + AutoWahSkewedFaces... right after the
  # phaser family (AutoWah mirrors Phaser). ChainRoundTrip.AutowahKnobs... rides
  # shard 6's ChainRoundTrip suite token -- NOT listed here (double-coverage
  # trap; same law as PhaserKnobs).
  # The C-1 Chorus wave appends C1ChorusTest + SweepKindC1ChorusEveryParamIsLive
  # (C-1 mirrors the chorus family; the sweep unit is listed explicitly because
  # AllParamsSweep packs at TEST granularity). The new ChainRoundTrip.C1Chorus*
  # tests ride shard 6's ChainRoundTrip suite token -- NOT listed here
  # (double-coverage trap).
  "AllParamsSweep.SweepKindRackReverbMode15EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode20EveryParamIsLive UniModChain DatGuards AllParamsSweep.SweepKindUniModEveryParamIsLive VibratoTest VibratoSweepTest VibratoModeTest VibratoChainTest VibratoGuardTest VibratoStabilityTest VibratoLevelTest AllParamsSweep.SweepKindVibratoEveryParamIsLive PhaserTest PhaserSweepTest PhaserModeTest PhaserChainTest PhaserGuardTest PhaserStabilityTest PhaserLevelTest AllParamsSweep.SweepKindPhaserEveryParamIsLive PhaserRateScale AutoWahTest AutoWahSweepTest AutoWahModeTest AutoWahChainTest AutoWahGuardTest AutoWahStabilityTest AutoWahLevelTest AllParamsSweep.SweepKindAutoWahEveryParamIsLive AutoWahSkewedFaces AllParamsSweep.SweepKindCompressorEveryParamIsLive StudioCompProbeTest.ModeParamLiveInertTableFetBlack StudioCompProbeTest.ModeParamLiveInertTableStudioVca AllParamsSweep.SweepKindSpringReverbEveryParamIsLive AllParamsSweep.SweepKindConvolutionEveryParamIsLive AllParamsSweep.SweepKindCabinetEveryParamIsLive AllParamsSweep.SweepKindChorusEveryParamIsLive ConvolutionReverb EqPostRoutingTest StudioCompProbeTest.AllModesDifferPairwise ConvolutionExport ChainDuplicateTest AmpHeadToneStackTest StateCacheTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/BrightHallNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/CathedralTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/MediumRoomNormal PitchShiftTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/BlackHoleNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/79ChamberTight NamNormalizeTest IrConvolutionTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/SmallRoomLush AddAtSlot PlateFamily CompressorTest NamEngineAliasingTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/VintagePlateLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/GoldPlateNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/LargeChamberLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearSmallNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearLargeNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearHugeLush SpringIR AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/MediumRoomNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/AmbienceLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/CathedralNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/PlateLush RtWorkerPoolTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/79ChamberTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/DeepBlueDayNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/DarkPlateTight SpringTest NamEngineLayoutTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/Surf63SpringTight StereoOffsetTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearLargeNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/VintagePlateNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/GoldPlateNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/LargeChamberTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/ReverseTapsNormal TremoloTest RoomTest C1ChorusTest AllParamsSweep.SweepKindC1ChorusEveryParamIsLive"
  # shard 6: 144.1 s, 58 unit(s)
  "AllParamsSweep.SweepKindRackReverbMode01EveryParamIsLive AllParamsSweep.SweepKindRackReverbMode04EveryParamIsLive ProcessorTest MultiCoreTest AllParamsSweep.SweepKindStudioReverbEveryParamIsLive ChainBranchTest StudioCompProbeTest.ModeParamLiveInertTableVca StudioCompProbeTest.ModeParamLiveInertTableParallel RackReverb ChainRoundTrip RetroReverbTest WaveChain ReverbTest StudioReverbSmallRoomWild StudioChorusTest TEMPMeasure Models/NamEngineTest AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/AmbienceLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/PlateTight StudioCompProbeTest.ModeSurvivesStateRoundTrip AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/CathedralLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/HallLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/HallTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/BlackHoleLush AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/DeepBlueDayNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/DarkPlateNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/DarkPlateTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/SmallRoomTight AmpHeadToneReport AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/80sGatedNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/Surf63SpringTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/Surf63SpringNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/GoldPlateTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/LiveRoomTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/LargeChamberTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearHugeNormal AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearSmallTight AllVoicesBothSpaces/StudioReverbSweep.KnobsAreLiveAndBounded/NonlinearSmallLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/BrightHallLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/BrightHallNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/TiledRoomLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/CathedralTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/HallLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/PlateNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/78DigitalNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/BlackHoleLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/DeepBlueDayTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/SmallRoomNormal SpreadTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/Surf63SpringLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearSmallNormal AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearHugeTight AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/NonlinearSmallLush PlateTest AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/LiveRoomLush AllVoicesBothSpaces/StudioReverbSweep.TailDecaysAfterBurst/ReverseTapsTight HallTest JuneChorusLevelTest"
)

# Suites pinned to their own SEQUENTIAL pass (run after the parallel batch,
# one process each): the escape hatch for a suite that flakes under parallel
# load — pin it here rather than loosening any assertion (watch list: the
# "Baseline failures and flake triage" section of
# openwiki/build-and-ops/dsp-test-suite.md). Empty = nothing pinned.
SHARD_SERIAL_EXTRA=()

# ---------------------------------------------------------------------------
# Mode parsing
# ---------------------------------------------------------------------------
MODE="default"
QUICK_PATTERNS=()
PASSTHROUGH=""
# --jobs N|auto: shard count for DEFAULT mode only (all other modes are
# targeted and stay sequential). Pre-scanned so it can combine with any mode.
JOBS="auto"
_positional=()
while [ $# -gt 0 ]; do
  case "$1" in
    --jobs)
      JOBS="${2:-}"
      [ -n "$JOBS" ] || { echo "usage: $0 --jobs N|auto" >&2; exit 2; }
      shift 2 ;;
    *) _positional+=("$1"); shift ;;
  esac
done
if [ ${#_positional[@]} -gt 0 ]; then set -- "${_positional[@]}"; else set --; fi
case "${1:-}" in
  --quick)
    shift
    if [ $# -eq 0 ]; then
      echo "usage: $0 --quick <gtest-filter-pattern> [...]" >&2
      exit 2
    fi
    MODE="quick"
    QUICK_PATTERNS=("$@")
    ;;
  --bench)     shift; MODE="bench" ;;
  --known-bad) shift; MODE="known-bad" ;;
  --all-extra) shift; MODE="all-extra" ;;
  "") ;;
  --*) echo "unknown mode: $1 (see the header of this script)" >&2; exit 2 ;;
  *)   MODE="passthrough"; PASSTHROUGH="$1" ;;
esac

if [ "$JOBS" != "auto" ] && ! [[ "$JOBS" =~ ^[1-9][0-9]*$ ]]; then
  echo "usage: --jobs N (>= 1) or auto" >&2
  exit 2
fi
if [ "$MODE" != "default" ] && [ "$JOBS" != "auto" ] && [ "$JOBS" != "1" ]; then
  echo "[test-dsp] note: --jobs only affects the default mode; ${MODE} is sequential anyway"
fi

join_colon() { local IFS=":"; echo "$*"; }
KB_FILTER=$(join_colon ${KNOWN_BAD_TESTS[@]+"${KNOWN_BAD_TESTS[@]}"})
BM_FILTER=$(join_colon "${BENCHMARK_TESTS[@]}")

# The negative tier filter shared by the default mode and every shard
# ("-A:B" excludes A and B; an empty known-bad tier must NOT leave a dangling
# "-:" for gtest to mis-parse).
if [ -n "$KB_FILTER" ]; then
  EXCL_FILTER="${KB_FILTER}:${BM_FILTER}"
else
  EXCL_FILTER="${BM_FILTER}"
fi

if [ "$MODE" = "known-bad" ] && [ -z "$KB_FILTER" ]; then
  echo "[test-dsp] known-bad tier is EMPTY — nothing selected, rc=0."
  echo "[test-dsp] (the fix wave 2026-12-05 greened and returned all seven"
  echo "[test-dsp]  quarantined tests; the tier mechanism is retained.)"
  exit 0
fi

case "$MODE" in
  default)     FILTER="-${EXCL_FILTER}" ;;
  bench)       FILTER="${BM_FILTER}" ;;
  known-bad)   FILTER="${KB_FILTER}" ;;
  all-extra)   FILTER="${EXCL_FILTER}" ;;
  passthrough) FILTER="${PASSTHROUGH}" ;;
  quick)       FILTER="$(join_colon "${QUICK_PATTERNS[@]}")-${EXCL_FILTER}" ;;
esac

# ---------------------------------------------------------------------------
# Build
# ---------------------------------------------------------------------------
if [ ! -f "${BUILD_DIR}/CMakeCache.txt" ]; then
  cmake -B "${BUILD_DIR}" -S . -DCMAKE_BUILD_TYPE=Release
fi

cmake --build "${BUILD_DIR}" --target DspTests

BIN=$(find "${BUILD_DIR}/test" -type f \( -name DspTests -o -name DspTests.exe \) | head -1)
if [ -z "$BIN" ]; then
  echo "DspTests binary not found under ${BUILD_DIR}/test" >&2
  exit 1
fi

# ---------------------------------------------------------------------------
# Run (with silent-0 guards)
# ---------------------------------------------------------------------------
count_selected() {
  # Tests the composed filter will select (gtest_list_tests prints suite names
  # unindented and test names indented by two spaces).
  "$BIN" --gtest_list_tests --gtest_filter="$1" 2>/dev/null | grep -c '^ ' || true
}

RUN_LOG=$(mktemp /tmp/t3k-test-dsp-XXXXXX.log)

N_SELECTED=$(count_selected "$FILTER")
echo "[test-dsp] mode=${MODE} filter='${FILTER}' -> ${N_SELECTED} test(s) selected"
if [ "$N_SELECTED" -eq 0 ]; then
  echo "[test-dsp] FAIL: the composed filter selects 0 tests (tier-list drift?)" >&2
  exit 1
fi

# ---------------------------------------------------------------------------
# Default-mode shard runner
# ---------------------------------------------------------------------------
list_default_suites() {
  # Suite names the default filter selects (gtest prints suite lines
  # unindented with a trailing dot, test lines indented).
  "$BIN" --gtest_list_tests --gtest_filter="$FILTER" 2>/dev/null \
    | grep -v '^ ' | sed 's/\.$//' | grep -v '^$' | sort -u
}

list_default_tests() {
  # Full "Suite.Test" names the default filter selects (one list call; the
  # staleness check expands plan units against this). gtest_list_tests prints
  # suite lines unindented with a trailing dot; test lines indented two
  # spaces, optionally followed by a "  # GetParam() = ..." comment
  # (parameterized tests) which must be stripped.
  "$BIN" --gtest_list_tests --gtest_filter="$FILTER" 2>/dev/null | awk '
    /^[^ ]/ { suite = $0; sub(/\.$/, "", suite); next }
    /^ /    { if (NF) print suite "." $1 }
  '
}

is_test_granular_suite() { # $1 = suite name; 0 (true) when it packs at TEST granularity
  local s
  for s in ${SHARD_TEST_GRANULAR_SUITES[@]+"${SHARD_TEST_GRANULAR_SUITES[@]}"}; do
    [ "$s" = "$1" ] && return 0
  done
  return 1
}

unit_filter() { # space-separated units -> positive gtest filter
  # Suite names get ".*"; full "Suite.Test" names pass through verbatim.
  local IFS=' ' u star='*' out=""
  for u in $1; do
    case "$u" in
      *.*) out+="${out:+:}${u}" ;;
      *)   out+="${out:+:}${u}.${star}" ;;
    esac
  done
  echo "$out"
}

expand_plan_units() { # stdin: plan tokens (one per line); stdout: the full
  # test names each token covers. Test tokens emit verbatim (existence is
  # checked by the caller's set comparison); suite tokens emit every detected
  # test of that suite.
  awk 'NR==FNR { tok[$0] = 1; if (index($0, ".") > 0) print $0; next }
       { i = index($0, "."); if (i > 0 && (substr($0, 1, i - 1) in tok)) print $0 }' \
    - <(printf '%s\n' "${DETECTED_TESTS[@]+${DETECTED_TESTS[@]}}")
}

suite_tests() { # $1 = suite name; stdout: that suite's detected full test names
  printf '%s\n' "${DETECTED_TESTS[@]+${DETECTED_TESTS[@]}}" \
    | awk -v s="$1" '{ j = index($0, "."); if (substr($0, 1, j - 1) == s) print $0 }'
}

auto_pack() { # $1 = K; stdin = sorted units (suite names or full test names);
  # stdout = K space-separated shard lists. Opaque round-robin: granular
  # suites arrive pre-expanded to their tests by the caller.
  local k=$1 i=0 s b
  local -a bins=()
  for ((i = 0; i < k; i++)); do bins[i]=""; done
  while read -r s; do
    [ -n "$s" ] || continue
    bins[$((i % k))]="${bins[$((i % k))]} $s"
    i=$((i + 1))
  done
  for b in "${bins[@]}"; do printf '%s\n' "${b# }"; done
}

strip_serial_extra() { # $1 = space-separated units; drops units whose SUITE is
  # a SHARD_SERIAL_EXTRA member (a test unit's suite is the text before the
  # first '.')
  local IFS=' ' u e suite list=$1 out="" skip
  for u in $list; do
    suite=$u
    case "$u" in *.*) suite=${u%%.*} ;; esac
    skip=0
    for e in ${SHARD_SERIAL_EXTRA[@]+"${SHARD_SERIAL_EXTRA[@]}"}; do
      [ "$suite" = "$e" ] && skip=1
    done
    [ "$skip" -eq 0 ] && out+="${out:+ }$u"
  done
  echo "$out"
}

run_shard() { # $1 = label, $2 = space-separated units; results into $SHARD_DIR
  local label=$1 units
  units=$(strip_serial_extra "$2")
  local full pos n t0 t1 rc
  pos=$(unit_filter "$units")
  if [ -z "$pos" ]; then
    echo 0 > "${SHARD_DIR}/${label}.rc"
    echo 0 > "${SHARD_DIR}/${label}.count"
    echo 0 > "${SHARD_DIR}/${label}.wall"
    echo 0 > "${SHARD_DIR}/${label}.rss"
    echo "" > "${SHARD_DIR}/${label}.suites"
    return 0
  fi
  full="${pos}-${EXCL_FILTER}"
  n=$(count_selected "$full")
  echo "$units" > "${SHARD_DIR}/${label}.suites"
  if [ "$n" -eq 0 ]; then
    echo "[test-dsp] FAIL: shard '${label}' selects 0 tests (silent-0 trap; plan stale?)" >&2
    echo 1 > "${SHARD_DIR}/${label}.rc"
    echo 0 > "${SHARD_DIR}/${label}.count"
    echo 0 > "${SHARD_DIR}/${label}.wall"
    return 0
  fi
  t0=$(date +%s)
  local rss="${SHARD_DIR}/${label}.rss"
  set +e
  if [ -x /usr/bin/time ]; then
    # Peak-RSS capture per shard (2026-12-05 OOM-guard wave): a double-run of
    # two 6-shard defaults cascaded into a global OOM (one DspTests at 9.7 GB
    # anon-RSS). %M = max resident set size in kB (GNU time).
    /usr/bin/time -f '%M' -o "$rss" "$BIN" --gtest_filter="$full" \
      > "${SHARD_DIR}/${label}.log" 2>/dev/null
    # rc MUST be captured immediately after the binary: any command between
    # the invocation and `rc=$?` (the fallback branch's rss echo once did)
    # clobbers the exit status and turns a failing shard into a false green
    # (audit wave 3, W3-1).
    rc=$?
  else
    "$BIN" --gtest_filter="$full" > "${SHARD_DIR}/${label}.log" 2>&1
    rc=$?
    echo 0 > "$rss"
  fi
  set -e
  t1=$(date +%s)
  echo "$rc" > "${SHARD_DIR}/${label}.rc"
  echo "$n" > "${SHARD_DIR}/${label}.count"
  echo "$((t1 - t0))" > "${SHARD_DIR}/${label}.wall"
  [ -s "$rss" ] || echo 0 > "$rss"
}

RC=0
if [ "$MODE" = "default" ] && [ "$JOBS" != "1" ]; then
  SHARD_DIR=$(mktemp -d /tmp/t3k-shard-XXXXXX)
  mapfile -t DETECTED_SUITES < <(list_default_suites)
  N_SUITES=${#DETECTED_SUITES[@]}
  mapfile -t DETECTED_TESTS < <(list_default_tests)

  # Resolve shard count and per-shard unit lists.
  if [ "$JOBS" = "auto" ]; then
    SHARD_N=$SHARD_K
    [ "$SHARD_N" -gt "$N_SUITES" ] && SHARD_N=$N_SUITES
  else
    SHARD_N=$JOBS
    if [ "$SHARD_N" -gt "${#SHARD_PLAN[@]}" ]; then
      echo "[test-dsp] note: --jobs ${SHARD_N} capped to the ${#SHARD_PLAN[@]}-shard plan"
      SHARD_N=${#SHARD_PLAN[@]}
    fi
  fi

  # Staleness at TEST granularity: expand every plan unit against the binary's
  # default-tier test list; the plan must cover exactly that set, once each
  # (a suite token covers whatever the suite currently holds; a full test name
  # must still exist). Any drift -- missing test, extra test, double coverage,
  # renamed suite -- falls back to auto-pack rather than mis-running.
  PLAN_COVER=$(printf '%s\n' "${SHARD_PLAN[@]}" | tr ' ' '\n' | grep -v '^$' \
    | sort -u | expand_plan_units | sort)
  DETECTED_TESTS_SORTED=$(printf '%s\n' "${DETECTED_TESTS[@]}" | sort)
  N_COVER=$(printf '%s\n' "$PLAN_COVER" | grep -c . || true)
  N_COVER_U=$(printf '%s\n' "$PLAN_COVER" | sort -u | grep -c . || true)
  SHARD_GROUPS=()
  if [ "$PLAN_COVER" != "$DETECTED_TESTS_SORTED" ] || [ "$N_COVER" -ne "$N_COVER_U" ]; then
    echo "[test-dsp] shard plan is STALE (test-coverage drift vs the binary) — auto-packing alphabetically into ${SHARD_N} shard(s)"
    # Fallback units: granular suites expand to their individual tests, other
    # suites stay whole. Round-robin balances by count, not weight.
    mapfile -t PACK_UNITS < <(
      printf '%s\n' "${DETECTED_SUITES[@]}" | while read -r s; do
        [ -n "$s" ] || continue
        if is_test_granular_suite "$s"; then suite_tests "$s"; else echo "$s"; fi
      done | sort)
    mapfile -t SHARD_GROUPS < <(printf '%s\n' "${PACK_UNITS[@]}" | auto_pack "$SHARD_N")
  else
    # Round-robin merge when fewer shards are requested than the plan has.
    for ((g = 0; g < SHARD_N; g++)); do SHARD_GROUPS[g]=""; done
    for ((g = 0; g < ${#SHARD_PLAN[@]}; g++)); do
      i=$((g % SHARD_N))
      SHARD_GROUPS[i]="${SHARD_GROUPS[i]} ${SHARD_PLAN[$g]}"
    done
  fi

  echo "[test-dsp] sharding the default run into ${SHARD_N} shard(s) (logs: ${SHARD_DIR})"
  SHARD_LABELS=()
  pids=()
  for ((g = 0; g < ${#SHARD_GROUPS[@]}; g++)); do
    label="shard$((g + 1))"
    SHARD_LABELS+=("$label")
    run_shard "$label" "${SHARD_GROUPS[$g]}" &
    pids+=($!)
  done
  # Serial-extra suites: pinned out of the parallel batch, one sequential
  # process each (run after the parallel wall so they see no shard load).
  for e in ${SHARD_SERIAL_EXTRA[@]+"${SHARD_SERIAL_EXTRA[@]}"}; do
    label="serial-${e//\//_}"
    SHARD_LABELS+=("$label")
  done
  for p in "${pids[@]}"; do wait "$p" || true; done
  # Serial shards run sequentially, after the parallel wall (no shard load).
  for e in ${SHARD_SERIAL_EXTRA[@]+"${SHARD_SERIAL_EXTRA[@]}"}; do
    label="serial-${e//\//_}"
    run_shard "$label" "$e"
  done

  # Aggregate: per-shard summary table, per-shard silent-0 + RC, coverage total.
  RC=0
  TOTAL_RAN=0
  FAILED_SHARDS=()
  echo "[test-dsp] shard results:"
  for label in "${SHARD_LABELS[@]}"; do
    rc=$(cat "${SHARD_DIR}/${label}.rc")
    n=$(cat "${SHARD_DIR}/${label}.count")
    wall=$(cat "${SHARD_DIR}/${label}.wall")
    rss=$(cat "${SHARD_DIR}/${label}.rss" 2>/dev/null || echo 0)
    TOTAL_RAN=$((TOTAL_RAN + n))
    if [ "$rc" -ne 0 ] || grep -qE '^\[==========\] Running 0 tests' "${SHARD_DIR}/${label}.log" 2>/dev/null; then
      FAILED_SHARDS+=("$label")
    fi
    printf '  %-24s %5s s  %5d tests  rc=%s  peakRSS=%sMB\n' "$label" "$wall" "$n" "$rc" "$((rss / 1024))"
  done
  if [ "$TOTAL_RAN" -ne "$N_SELECTED" ]; then
    echo "[test-dsp] FAIL: shards covered ${TOTAL_RAN} tests but the default filter selects ${N_SELECTED} (plan/coverage drift)" >&2
    RC=1
  fi
  for label in "${FAILED_SHARDS[@]+${FAILED_SHARDS[@]}}"; do
    echo "[test-dsp] shard '${label}' FAILED:" >&2
    grep -E '^\[  FAILED  \]' "${SHARD_DIR}/${label}.log" 2>/dev/null | head -20 >&2
  done
  if [ ${#FAILED_SHARDS[@]} -gt 0 ]; then
    echo "[test-dsp] ${#FAILED_SHARDS[@]} shard(s) failed: ${FAILED_SHARDS[*]} (logs kept in ${SHARD_DIR})" >&2
    RC=1
  else
    echo "[test-dsp] all ${#SHARD_LABELS[@]} shard(s) green; ${TOTAL_RAN} test(s) total (logs kept in ${SHARD_DIR})"
  fi
else
  set +e
  if [ -x /usr/bin/time ]; then
    /usr/bin/time -f '%M' -o "${RUN_LOG}.rss" "$BIN" --gtest_filter="$FILTER" 2>&1 | tee "$RUN_LOG"
    RC=${PIPESTATUS[0]}
  else
    "$BIN" --gtest_filter="$FILTER" 2>&1 | tee "$RUN_LOG"
    RC=${PIPESTATUS[0]}
  fi
  set -e
  if [ -s "${RUN_LOG}.rss" ]; then
    echo "[test-dsp] peak RSS: $(( $(cat "${RUN_LOG}.rss") / 1024 )) MB"
  fi

  if grep -qE '^\[==========\] Running 0 tests' "$RUN_LOG"; then
    echo "[test-dsp] FAIL: gtest ran 0 tests (silent-0 trap) for filter '${FILTER}'" >&2
    exit 1
  fi
fi

exit "$RC"