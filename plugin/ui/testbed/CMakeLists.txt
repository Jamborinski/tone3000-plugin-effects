# Native UI testbed (see plugin/docs/native-ui.md §7). Standalone project so a
# UI iteration never rebuilds the DSP:
#
#   cmake -S plugin/ui/testbed -B build-ui -DCMAKE_BUILD_TYPE=Debug
#   cmake --build build-ui -j
#   build-ui/UiTestbed_artefacts/Debug/UiTestbed.app/Contents/MacOS/UiTestbed --capture out
#
# Also reachable from the plugin build with -DT3K_BUILD_UI_TESTBED=ON, which
# registers `UiTestbed --selftest` with ctest next to the DSP suite.
cmake_minimum_required(VERSION 3.22)
project(UiTestbed VERSION 1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (NOT TARGET juce::juce_core)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../libs/juce" juce EXCLUDE_FROM_ALL)
endif()

juce_add_gui_app(UiTestbed PRODUCT_NAME "UiTestbed" COMPANY_NAME "TONE3000")

include("${CMAKE_CURRENT_SOURCE_DIR}/../NativeUi.cmake")
t3k_add_native_ui(UiTestbed)

target_sources(UiTestbed PRIVATE
    Main.cpp
    Bench.h
    Bench.cpp
    Compare.h
    Compare.cpp
    Drive.h
    Drive.cpp
    Host.h
    Host.cpp
    MockBackend.h
    MockBackend.cpp
    MockSession.h
    MockSession.cpp
    MockSignal.h
    MockSignal.cpp
    ProcessStats.h
    ProcessStats.cpp
    Scenarios.h
    Scenarios.cpp
    SelfTests.h
    SelfTests.cpp
    NodeViewE2E.h
    NodeViewE2E.cpp
    # The Overdrive engine has an impl file (Overdrive::modeName) that the UI
    # (EffectTile/NodeView mode dropdowns) references; link it so the testbed
    # resolves the symbol (the native-UI GLOB only carries the amp-head impls).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/overdrive/Overdrive.cpp"
    # The RetroReverb engine likewise (RetroReverb::modeName in the mode combos).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/retroreverb/RetroReVerb.cpp"
    # The Rack Reverb engine impl (RackReverb::modeName in the mode combos) +
    # the reverb DSP core it wraps (reverbbuffer.cpp).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/rackreverb/RackReverb.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/rackreverb/reverbbuffer.cpp"
    # The Studio Compressor engine likewise (StudioCompressor::modeName in the
    # mode combos) + the multi-comp core it wraps (MultiCompDSP.cpp).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studiocompressor/StudioCompressor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studiocompressor/engine/MultiCompDSP.cpp"
    # The Spring Reverb engine impl (SpringReverb.cpp) -- same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/springreverb/SpringReverb.cpp"
    # The Ocean Reverb engine impl (OceanReverb.cpp) -- same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/oceanreverb/OceanReverb.cpp"
    # The FET Compressor engine impl (FetCompressor.cpp) -- same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/fetcompressor/FetCompressor.cpp"
    # The BBD Delay engine impl (BbdDelay.cpp) -- same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/bbd_delay/BbdDelay.cpp"
    # The Studio Chorus engine impl (StudioChorus.cpp) -- the mode combo is a
    # preset loader that calls StudioChorus::modeName / presetForMode.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/chorus/StudioChorus.cpp"
    # The Uni-Mod engine impl (UniMod.cpp) -- the tile/strip mode controls
    # call UniMod::modeName / kNumModes.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/unimod/UniMod.cpp"
    # The Vibrato engine impl (Vibrato.cpp) -- same reason (the mode line and
    # family menu call Vibrato::modeName / kNumModes).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/vibrato/Vibrato.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/phaser/Phaser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/autowah/AutoWah.cpp"
    # The Studio Reverb engine impl (StudioReVerb.cpp) -- same reason, plus
    # the srverb engine core it wraps (SREngineCore.cpp pulls in the config
    # tables + the section/burst DSP + the legacy engine port).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/StudioReVerb.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/SREngineCore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/EngineConfigTables.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/dsp/SectionReverbEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/dsp/NonLinBurstEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/DattorroPlateVintage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/DattorroTank.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/DiffusionStage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/EarlyReflections.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/FDNReverb.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/NonLinearEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/OctaveGEQDesign.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/OutputDiffusion.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/QuadTank.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/ReverseRoomEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/ShimmerEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/SixAPTankEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/SpringEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/VelvetTail.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/SharedReverbEngine.cpp"
    # The 224 engine's hall impl (RetroReVerb.cpp calls retroreverb::Hall::*).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/retroreverb/hall.cpp"
    # The generic preset store (NodeView's preset Save/Load/Delete).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/PresetStore.cpp"
    # The app-data root (PresetStore.cpp calls t3k::appdata::root()).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/AppData.cpp"
)

target_compile_definitions(UiTestbed PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_WEBP=0
    JUCE_USE_CURL=0
    # Captures pump the message loop synchronously between drive steps.
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:UiTestbed,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="1.0"
    T3K_TESTBED_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)

target_link_libraries(UiTestbed PRIVATE
    juce::juce_gui_extra
    juce::juce_audio_processors
    juce::juce_audio_utils
    # The SpringReverb engine (ChainBlock.h -> SpringReverb.h) uses
    # juce::dsp::DelayLine from the juce_dsp module.
    juce::juce_dsp
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
    # The e2e command layer (inert unless launched with --e2e-test-port=N).
    focusrite-e2e::focusrite-e2e
)

# TileShot (docs/agents/ui-snapshots.md): render ONE gallery tile with a
# deterministic fixture state into a PNG and diff it against an approved
# golden in goldens/. Deliberately NOT a ctest target: goldens are
# re-approved by a human (--regen) and must be compared on the platform's
# own rasteriser.
juce_add_gui_app(TileShot PRODUCT_NAME "TileShot" COMPANY_NAME "TONE3000")

include("${CMAKE_CURRENT_SOURCE_DIR}/../NativeUi.cmake")
t3k_add_native_ui(TileShot)

target_sources(TileShot PRIVATE
    TileShot.cpp
    Compare.h
    Compare.cpp
    MockBackend.h
    MockBackend.cpp
    MockSession.h
    MockSession.cpp
    MockSignal.h
    MockSignal.cpp
    # Same as UiTestbed: the UI references Overdrive::modeName (defined in
    # Overdrive.cpp), which the native-UI GLOB does not carry.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/overdrive/Overdrive.cpp"
    # ...and RetroReverb::modeName (RetroReVerb.cpp), same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/retroreverb/RetroReVerb.cpp"
    # ...and RackReverb::modeName (RackReverb.cpp) + the reverb DSP core it
    # wraps (reverbbuffer.cpp), same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/rackreverb/RackReverb.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/rackreverb/reverbbuffer.cpp"
    # ...and StudioCompressor::modeName (StudioCompressor.cpp) + the multi-comp core
    # it wraps (MultiCompDSP.cpp), same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studiocompressor/StudioCompressor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studiocompressor/engine/MultiCompDSP.cpp"
    # ...and the 224 engine's hall impl (RetroReVerb.cpp calls retroreverb::Hall::*).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/retroreverb/hall.cpp"
    # ...and the Spring Reverb engine impl (SpringReverb.cpp), same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/springreverb/SpringReverb.cpp"
    # ...and the Ocean Reverb engine impl (OceanReverb.cpp), same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/oceanreverb/OceanReverb.cpp"
    # ...and the FET Compressor engine impl (FetCompressor.cpp), same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/fetcompressor/FetCompressor.cpp"
    # ...and the BBD Delay engine impl (BbdDelay.cpp), same reason.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/bbd_delay/BbdDelay.cpp"
    # ...and the Studio Chorus engine impl (StudioChorus.cpp), same reason
    # (the mode combo preset loader calls StudioChorus::modeName / presetForMode).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/chorus/StudioChorus.cpp"
    # ...and the Uni-Mod engine impl (UniMod.cpp), same reason (the mode
    # controls call UniMod::modeName / kNumModes).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/unimod/UniMod.cpp"
    # ...and the Vibrato engine impl (Vibrato.cpp), same reason (the mode
    # controls call Vibrato::modeName / kNumModes).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/vibrato/Vibrato.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/phaser/Phaser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/autowah/AutoWah.cpp"
    # ...and the Studio Reverb engine impl (StudioReVerb.cpp), same reason,
    # plus the srverb engine core it wraps (config tables + section/burst
    # DSP + the legacy engine port).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/StudioReVerb.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/SREngineCore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/EngineConfigTables.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/dsp/SectionReverbEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/dsp/NonLinBurstEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/DattorroPlateVintage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/DattorroTank.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/DiffusionStage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/EarlyReflections.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/FDNReverb.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/NonLinearEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/OctaveGEQDesign.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/OutputDiffusion.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/QuadTank.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/ReverseRoomEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/ShimmerEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/SixAPTankEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/SpringEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/VelvetTail.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/effects/studioreverb/engine/legacy/SharedReverbEngine.cpp"
    # The generic preset store (NodeView's preset Save/Load/Delete).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/PresetStore.cpp"
    # The app-data root (PresetStore.cpp calls t3k::appdata::root()).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/AppData.cpp"
)

target_compile_definitions(TileShot PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_WEBP=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:TileShot,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="1.0"
    T3K_TESTBED_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)

target_link_libraries(TileShot PRIVATE
    juce::juce_gui_extra
    juce::juce_audio_processors
    juce::juce_audio_utils
    # Same as UiTestbed: the SpringReverb engine needs juce::juce_dsp.
    juce::juce_dsp
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)

# juce-end-to-end (m04873/m04938): a command-socket test layer for the
# testbed. It is a SUPPLEMENT to DspTests / the selftest / the TileShot
# goldens, never a replacement. UiTestbed links it; the shipped plugin does
# not. The JS side (plugin/ui/testbed/e2e) drives node-drag-*/node-geometry/
# node-screenshot against a VISIBLE testbed window on X.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../libs/focusrite-e2e"
                focusrite-e2e)

# Pure-logic unit tests (parsers, wrapping, OAuth, token refresh, the
# connection gate's state machine, tuner math). Captures are not registered:
# they are reviewed by eye or diffed against a previous run, not asserted.
enable_testing()
add_test(NAME UiSelfTests COMMAND UiTestbed --selftest)
