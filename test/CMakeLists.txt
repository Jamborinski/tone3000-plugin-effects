# TONE3000 DSP test suite.
# A GTest console app exercising the chain's DSP invariants (oversampler,
# NamEngine phase interleaving, IR base-rate islands) against the real model
# and IR assets in test/files. Build and run locally:
#
#   ./script/test-dsp.sh                     # configure/build/run in one go
#   ./script/test-dsp.sh 'IrConvolutionTest.*'   # gtest filter
#
# or by hand: cmake --build build --target DspTests, then run the binary in
# build/test/DspTests_artefacts (also registered with ctest).

# The root project only enables CXX; the JUCE modules this app pulls in
# (juce_graphics via juce_audio_processors) include a C source.
enable_language(C)

# Touch gesture state needs neither the DSP nor a GUI/display server.
add_executable(EqPinchTests ui/eq_pinch_tests.cpp)
target_include_directories(EqPinchTests PRIVATE ../plugin/ui)
add_test(NAME EqPinchTests COMMAND EqPinchTests)

juce_add_console_app(DspTests PRODUCT_NAME "DspTests")

target_sources(DspTests PRIVATE
    src/amphead_degenerate_corner_tests.cpp
    src/amphead_knob_tests.cpp
    src/amphead_knob_pop_tests.cpp
    src/amphead_power_tone_tests.cpp
    src/amphead_static_table_tests.cpp
    src/amphead_static_voicing_tests.cpp
    src/amphead_tone_direction_tests.cpp
    src/amphead_tone_report.cpp
    src/amp_persist_tests.cpp
    src/chain_snapshot_migration_tests.cpp
    src/audition_tests.cpp
    src/auto_offset_tests.cpp
    src/branch_tests.cpp
    src/budget_convolver_cost_tests.cpp
    src/conv_digest_pin_tests.cpp
    src/cabinet_tests.cpp
    src/clipboard_tests.cpp
    src/content_hash_tests.cpp
    src/convolution_reverb_tests.cpp
    src/dsp_tests.cpp
    src/dat_probe_tests.cpp
    src/dual_mono_tests.cpp
    src/duplicate_tests.cpp
    src/effect_tests.cpp
    src/uni_mod_tests.cpp
    src/uni_mod_drama_probe.cpp
    src/studio_chorus_tests.cpp
    src/spring_full_family.cpp
    src/reverb_ceiling_p0_tests.cpp
    src/reverb_quality_p1_tests.cpp
    src/reverb_probe_tmp.cpp
    src/room_probe_tmp.cpp
    src/chamber_probe_tmp.cpp
    src/spring_noise_burst.cpp
    src/state_size_tests.cpp
    src/studio_delay_tests.cpp
    src/studio_delay_sonic_probe.cpp
    src/studio_delay_audit_probe.cpp
    src/overdrive_tests.cpp
    src/retro_reverb_tests.cpp
    src/retro_reverb_digest_pin_tests.cpp
    src/studio_compressor_tests.cpp
    src/all_params_sweep_tests.cpp
    src/studio_comp_probe_tests.cpp
    src/studio_comp_level_tests.cpp
    src/studio_comp_digest_pin_tests.cpp
    src/studio_comp_ceiling_tests.cpp
    src/bbd_delay_tests.cpp
    src/bbd_chorus_tests.cpp
    src/c1_chorus_tests.cpp
    src/c1_chorus_ceiling_tests.cpp
    src/stress8_tests.cpp
    src/amp_spring_tests.cpp
    src/amp_spring_rumble_probe.cpp
    src/rack_delay_tests.cpp
    src/tape_echo_tests.cpp
    src/eptape_tests.cpp
    src/junechorus_tests.cpp
    src/vibrato_tests.cpp
    src/phaser_tests.cpp
    src/autowah_tests.cpp
    src/rack_reverb_tests.cpp
    src/reverb_mix_parity_tests.cpp
    src/chain_load_param_restore_tests.cpp
    src/spring_reverb_effect_tests.cpp
    src/spring_reverb_bx15_probe.cpp
    src/ocean_reverb_effect_tests.cpp
    src/ocean_reverb_audible_diff_tests.cpp
    src/ocean_reverb_character_probe.cpp
    src/fet_compressor_effect_tests.cpp
    src/spring_conv_compare.cpp
    src/spring_ir_test.cpp
    src/effect_ui_scale_tests.cpp
    src/imperator_tests.cpp
    src/timotheos_tests.cpp
    src/echoboost_tests.cpp
    src/amptremolo_tests.cpp
    src/drive_block_wiring_tests.cpp
    src/studio_reverb_tests.cpp
    src/studio_reverb_digest_pin_tests.cpp
    src/studio_reverb_nonlin_decay_tests.cpp
    src/studio_reverb_sweep_tests.cpp
    src/studio_reverb_voice_mod_tests.cpp
    src/studio_reverb_state_restore_tests.cpp
    src/studio_reverb_small_room_wild_tests.cpp
    src/wave_tests.cpp
    src/volume_tests.cpp
    src/theme_palette_tests.cpp
    src/eq_chain_rate_tests.cpp
    src/eq_post_routing_tests.cpp
    src/factory_preset_tests.cpp
    src/gapless_preset_tests.cpp
    src/gate_tests.cpp
    src/host_program_tests.cpp
    src/ir_block_size_tests.cpp
    src/ir_classification_tests.cpp
    src/ir_stereo_tests.cpp
    src/ir_temp_file_tests.cpp
    src/latency_tests.cpp
    src/local_load_tests.cpp
    src/model_url_auth_tests.cpp
    src/merge_mixer_tests.cpp
    src/merge_tests.cpp
    src/midi_map_tests.cpp
    src/multicore_tests.cpp
    src/tierb_lane1_harness.cpp
    src/fast_wave_tables_tests.cpp
    src/tierb_lane2_harness.cpp
    src/reverb_fast_math_tests.cpp
    src/nam_block_size_tests.cpp
    src/nam_baked_latency_tests.cpp
    src/nam_normalize_tests.cpp
    src/nam_a2_engine_tests.cpp
    src/outgain_tests.cpp
    src/padless_wav_tests.cpp
    src/plate_comb_tests.cpp
    src/plate_family_tests.cpp
    src/plate_texture_tests.cpp
    src/pitch_shift_tests.cpp
    src/preset_tests.cpp
    src/preset_backup_tests.cpp
    src/processor_tests.cpp
    src/midi_map_tests.cpp
    src/node_model_tests.cpp
    src/spread_pre_tests.cpp
    src/spread_tests.cpp
    src/state_cache_tests.cpp
    src/swap_fade_tests.cpp
    src/tone_refresh_tests.cpp
    src/tuner_mute_tests.cpp
    src/tuner_tests.cpp
    src/worker_pool_tests.cpp
    # DELIBERATELY NOT compiled here: src/os_bench.cpp is a manual NAM CPU
    # benchmark with its own main() (build instructions in its header);
    # linking it would collide with DspTests' gtest main. It stays an
    # out-of-tree probe tool, not a dead source in this target.
    # Compiled straight from the plugin tree so the tests exercise the real
    # processor, not a copy. GUI sources are excluded; HEADLESS=1 below
    # compiles the processor exactly like the headless plugin build.
    ../plugin/src/AppData.cpp
    ../plugin/src/AutoOffset.cpp
    ../plugin/src/BlockEq.cpp
    ../plugin/src/BlockSpectrum.cpp
    ../plugin/src/ContentHash.cpp
    ../plugin/src/effects/conv/ConvolutionReverb.cpp
    ../plugin/src/effects/conv/BudgetConvolver.cpp
    ../plugin/src/effects/cabinet/IRCabinet.cpp
    ../plugin/src/effects/chorus/Chorus.cpp
    ../plugin/src/effects/chorus/StudioChorus.cpp
    ../plugin/src/effects/unimod/UniMod.cpp
    ../plugin/src/effects/vibrato/Vibrato.cpp
    ../plugin/src/effects/phaser/Phaser.cpp
    ../plugin/src/effects/autowah/AutoWah.cpp
    ../plugin/src/effects/delay/Delay.cpp
    ../plugin/src/effects/studio_delay/StudioDelay.cpp
    ../plugin/src/effects/overdrive/Overdrive.cpp
    ../plugin/src/effects/retroreverb/RetroReVerb.cpp
    ../plugin/src/effects/retroreverb/hall.cpp
    ../plugin/src/effects/rackreverb/RackReverb.cpp
    ../plugin/src/effects/rackreverb/reverbbuffer.cpp
    ../plugin/src/effects/studiocompressor/StudioCompressor.cpp
    ../plugin/src/effects/studiocompressor/engine/MultiCompDSP.cpp
    ../plugin/src/effects/studioreverb/StudioReVerb.cpp
    ../plugin/src/effects/studioreverb/engine/SREngineCore.cpp
    ../plugin/src/effects/studioreverb/engine/EngineConfigTables.cpp
    ../plugin/src/effects/studioreverb/engine/dsp/SectionReverbEngine.cpp
    ../plugin/src/effects/studioreverb/engine/dsp/NonLinBurstEngine.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/DattorroPlateVintage.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/DattorroTank.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/DiffusionStage.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/EarlyReflections.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/FDNReverb.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/NonLinearEngine.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/OctaveGEQDesign.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/OutputDiffusion.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/QuadTank.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/ReverseRoomEngine.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/ShimmerEngine.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/SixAPTankEngine.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/SpringEngine.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/VelvetTail.cpp
    ../plugin/src/effects/studioreverb/engine/legacy/SharedReverbEngine.cpp
    ../plugin/src/effects/bbd_delay/BbdDelay.cpp
    ../plugin/src/effects/tapeecho/TapeEcho.cpp
    ../plugin/src/effects/imperator/Imperator.cpp
    ../plugin/src/effects/timotheos/Timotheos.cpp
    ../plugin/src/effects/echoboost/EchoBoost.cpp
    ../plugin/src/effects/junechorus/JuneChorus.cpp
    ../plugin/src/effects/bbdchorus/BbdChorus.cpp
    ../plugin/src/effects/bbdchorus/bbd.cpp
    ../plugin/src/effects/bbdchorus/chorus.cpp
    ../plugin/src/effects/bbdchorus/lfos.cpp
    ../plugin/src/effects/c1chorus/C1Chorus.cpp
    ../plugin/src/effects/stress8/Stress8DSP.cpp
    ../plugin/src/effects/ampspring/AmpSpringDSP.cpp
    ../plugin/src/effects/eptape/EpTapeDSP.cpp
    ../plugin/src/effects/rackdelay/RackDelay.cpp
    ../plugin/src/effects/rackdelay/WetDelayBuffer.cpp
    ../plugin/src/effects/springreverb/SpringReverb.cpp
    ../plugin/src/effects/oceanreverb/OceanReverb.cpp
    ../plugin/src/effects/fetcompressor/FetCompressor.cpp
    ../plugin/src/LegacyParamIds.cpp
    ../plugin/src/MidiMapper.cpp
    ../plugin/src/NamEngine.cpp
    ../plugin/src/PresetFile.cpp
    ../plugin/src/PresetBackup.cpp
    ../plugin/src/PresetManager.cpp
    ../plugin/src/PresetStore.cpp
    ../plugin/src/Processor.cpp
    ../plugin/src/ProcessorChain.cpp
    ../plugin/src/ProcessorHistory.cpp
    ../plugin/src/ProcessorModelLoader.cpp
    ../plugin/src/ProcessorPresets.cpp
    ../plugin/src/ProcessorState.cpp
    ../plugin/src/Spread.cpp
    # Processor.cpp's constructor calls StandaloneStateAutosave::install().
    # Always the portable no-op stub here, never the .mm: the real observer
    # is iOS-standalone-only and this suite never runs there (the stub is
    # also what the plugin itself compiles to everywhere but iOS).
    ../plugin/src/StandaloneStateAutosave.cpp
    ../plugin/src/PitchShift.cpp
    ../plugin/src/StereoOffset.cpp
    # KnobScale make() scales format through labels::toFixed (the UI
    # readout formatter) -- the contract tests need its definition linked.
    ../plugin/ui/core/Labels.cpp
    # The NAM Amp tone-stack (real DSP, compiled from the plugin tree): the
    # dead-knob regression guard (amphead_knob_tests.cpp) drives the real
    # AmpHeadToneStack + its four auto-generated circuit TUs.
    ../plugin/src/effects/amphead/AmpHeadToneStack.cpp
    ../plugin/src/effects/amphead/AmpHeadAmpCircuits.cpp
    ../plugin/src/effects/amphead/AmpHeadAmpCircuitsGen1.cpp
    ../plugin/src/effects/amphead/AmpHeadAmpCircuitsAmps.cpp
    ../plugin/src/effects/amphead/AmpHeadAmpCircuitsOther.cpp
    # The rest of the amphead block: ProcessorState.cpp (already in this
    # target) serializes the power-tone / enhancer / graphic-EQ / input-filter
    # sub-modules, so their definitions must link too.
    ../plugin/src/effects/amphead/AmpHeadPowerTone.cpp
    ../plugin/src/effects/amphead/AmpHeadEnhancer.cpp
    ../plugin/src/effects/amphead/AmpHeadGraphicEq.cpp
    ../plugin/src/effects/amphead/AmpHeadInputFilter.cpp
    # The node grid's read-side model (NodeModel tests): the strip/drag
    # logic the node view paints from. ChainState is its data source.
    # EffectParams.cpp: the per-kind knob table the strip (and the EffectTile)
    # build from — the per-knob readout tests (strip_knob_tests.cpp) compile
    # the REAL face, not a copy.
    ../plugin/ui/views/nodeview/NodeModel.cpp
    ../plugin/ui/model/ChainState.cpp
    ../plugin/ui/views/gallery/EffectParams.cpp
    # The node strip's per-knob readout guards (m02657).
    src/strip_knob_tests.cpp
    # The node grid's add-at-slot guards (m02657 item 7): landToneBlock
    # fills a clicked mid-lane gap in place instead of prepending.
    src/add_at_slot_tests.cpp
    ../plugin/src/TunerDetector.cpp
)

target_include_directories(DspTests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include
    # Effects live in per-effect subdirs (effects/{delay,chorus,...}); the
    # bare-include style ("Reverb.h") resolves through these paths.
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/delay
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/studio_delay
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/overdrive
${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/retroreverb
${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/rackreverb
${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/retroreverb/engine
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/studiocompressor
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/studiocompressor/engine
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/studiocompressor/hardware
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/studiocompressor/dsp
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/studioreverb
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/src/effects/studioreverb/engine
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/bbd_delay
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/tapeecho
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/imperator
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/timotheos
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/echoboost
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/junechorus
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/bbdchorus
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/c1chorus
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/stress8
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/ampspring
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/eptape
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/rackdelay
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/chorus
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/unimod
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/vibrato
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/phaser
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/autowah
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/tremolo
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/amptremolo
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/compressor
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/reverb
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/springreverb
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/spring
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/oceanreverb
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/fetcompressor
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/conv
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/cabinet
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/wave
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/volume
    # The NAM Amp tone-stack headers (bare-include style, like the other
    # per-effect dirs above).
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/include/effects/amphead
    # Generated STATIC-voicing table + circuit masks live in the src tree
    # (AmpHeadStaticCircuits.h is included bare by the rollout-integrity test).
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/src/effects/amphead
    # KnobScale.h (the UI scale contract tests) needs the ui/core headers.
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/ui/core
    # NodeModel.h includes "model/ChainState.h" from the ui tree root.
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/ui
    # NodeModel.h itself lives in the nodeview subdir.
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/ui/views/nodeview
    # EffectParams.h (the strip's knob table) includes gallery-relative headers.
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/ui/views/gallery
    # ChainDomain.h pulls in the AudioDSPTools resampling boundary.
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/AudioDSPTools
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/AudioDSPTools/dsp/ResamplingContainer/Dependencies
    # NAM core + deps. Added explicitly (not via the NAM target) because on
    # macOS/Windows NAM is linked as a whole-archive *flag*, which doesn't
    # propagate the target's include directories.
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/NeuralAmpModelerCore
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/NeuralAmpModelerCore/Dependencies/eigen
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugin/NeuralAmpModelerCore/Dependencies/nlohmann
)

target_compile_definitions(DspTests PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_WEBP=0
    JUCE_USE_CURL=0
    # Prevent windows.h min/max macros from breaking std::min/std::max in
    # AudioDSPTools and plugin code (same as plugin/CMakeLists.txt).
    $<$<PLATFORM_ID:Windows>:NOMINMAX>
    # The processor compiles in its headless configuration (no editor /
    # standalone-window code); the DSP under test is identical.
    HEADLESS=1
    # midi_map_tests pumps the dispatch loop (runDispatchLoopUntil) to
    # deliver the MidiMapper's AsyncUpdater work; the plugin itself never
    # needs modal loops.
    JUCE_MODAL_LOOPS_PERMITTED=1
    # Absolute path to the test assets, so the binary runs from anywhere.
    T3K_TEST_FILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/files"
    # Absolute path to the repo root (trailing '/'), so default-tier tests
    # can reach the in-repo reference IR captures under research/ir-refs/
    # from any working directory (fix wave 2026-12-05, task #32).
    T3K_REPO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../"
    # Exposes is_a2_shape, which ProcessorModelLoader.cpp uses to gate
    # drop-loaded local NAM files (same as plugin/CMakeLists.txt).
    NAM_ENABLE_A2_FAST
)

target_link_libraries(DspTests
    PRIVATE
        juce::juce_dsp
        juce::juce_audio_formats
        juce::juce_audio_processors
        # NAM must be linked whole-archive so its self-registering config
        # parsers (WaveNet/ConvNet/LSTM static initializers) survive the
        # linker (same recipe as plugin/CMakeLists.txt).
        $<$<PLATFORM_ID:Darwin>:-Wl,-force_load,$<TARGET_FILE:NAM>>
        $<$<PLATFORM_ID:Linux>:-Wl,--whole-archive>
        $<$<PLATFORM_ID:Linux>:NAM>
        $<$<PLATFORM_ID:Linux>:-Wl,--no-whole-archive>
        # Windows/MSVC: /WHOLEARCHIVE (skip for GNU/MinGW, which uses --whole-archive)
        $<$<AND:$<PLATFORM_ID:Windows>,$<NOT:$<CXX_COMPILER_ID:GNU>>>:NAM>
        $<$<AND:$<PLATFORM_ID:Windows>,$<NOT:$<CXX_COMPILER_ID:GNU>>>:-WHOLEARCHIVE:$<TARGET_FILE:NAM>>
        # Windows/MinGW (GNU toolchain): GNU whole-archive (same recipe as Linux)
        $<$<AND:$<PLATFORM_ID:Windows>,$<CXX_COMPILER_ID:GNU>>:-Wl,--whole-archive>
        $<$<AND:$<PLATFORM_ID:Windows>,$<CXX_COMPILER_ID:GNU>>:NAM>
        $<$<AND:$<PLATFORM_ID:Windows>,$<CXX_COMPILER_ID:GNU>>:-Wl,--no-whole-archive>
        # dsp_tests.cpp provides main() (JUCE init + InitGoogleTest).
        GTest::gtest
    PUBLIC
        juce::juce_recommended_config_flags
)

add_dependencies(DspTests NAM)
# Relink when NAM changes (see plugin/CMakeLists.txt).
set_property(TARGET DspTests APPEND PROPERTY LINK_DEPENDS $<TARGET_FILE:NAM>)

include(GoogleTest)
# Discovery runs the binary once at build time to list its tests. The x86_64
# slice of a macOS build runs under Rosetta, whose first launch translates
# the whole binary while the rest of the build competes for the cores; that
# takes about as long as CMake's default 5 s allowance.
gtest_discover_tests(DspTests DISCOVERY_TIMEOUT 60)
