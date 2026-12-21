# The plugin UI (see plugin/docs/native-ui.md). Included by the plugin and
# by the testbed app; both call t3k_add_native_ui(<target>) to compile the
# backend-agnostic UI sources into themselves. The plugin adds
# ProcessorBackend/NativeEditor on top, the testbed adds MockBackend.

set(T3K_UI_DIR "${CMAKE_CURRENT_LIST_DIR}")

# Embedded fonts (Roboto Mono and Arimo, both Apache-2.0) and brand artwork,
# in their own namespace/header (UiBinaryData) so they read as UI assets.
if (NOT TARGET NativeUiAssets)
    juce_add_binary_data(NativeUiAssets
        NAMESPACE UiBinaryData
        HEADER_NAME UiBinaryData.h
        SOURCES
            "${T3K_UI_DIR}/assets/RobotoMono-Regular.ttf"
            "${T3K_UI_DIR}/assets/RobotoMono-Bold.ttf"
            "${T3K_UI_DIR}/assets/Arimo-Regular.ttf"
            "${T3K_UI_DIR}/assets/Arimo-Bold.ttf"
            "${T3K_UI_DIR}/assets/Arimo-Italic.ttf"
            "${T3K_UI_DIR}/assets/Arimo-BoldItalic.ttf"
            "${T3K_UI_DIR}/assets/t3k.svg"
            "${T3K_UI_DIR}/assets/t3k-mark.svg"
    )
    # Plugin formats are shared libraries; the object code needs to be PIC.
    set_target_properties(NativeUiAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# TONE3000 configuration comes from the repo-root .env (and .env.local
# overrides); a variable in the configure environment wins over both (CI
# passes the publishable key that way). See .env.example for the keys.
function(_t3k_read_env key default out)
    set(_value "${default}")
    foreach(_file "${T3K_UI_DIR}/../../.env" "${T3K_UI_DIR}/../../.env.local")
        if (EXISTS "${_file}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_file}")
            file(STRINGS "${_file}" _lines REGEX "^[ \t]*${key}=")
            foreach(_line ${_lines})
                string(REGEX REPLACE "^[ \t]*${key}=[ \t]*\"?([^\"]*)\"?[ \t]*$" "\\1" _value "${_line}")
            endforeach()
        endif()
    endforeach()
    if (DEFINED ENV{${key}} AND NOT "$ENV{${key}}" STREQUAL "")
        set(_value "$ENV{${key}}")
    endif()
    set(${out} "${_value}" PARENT_SCOPE)
endfunction()

_t3k_read_env(T3K_PUBLISHABLE_KEY "" T3K_PUBLISHABLE_KEY)
_t3k_read_env(T3K_API_DOMAIN "https://www.tone3000.com" T3K_API_DOMAIN)
_t3k_read_env(T3K_UPDATE_NOTICE "false" T3K_UPDATE_NOTICE)
string(REGEX REPLACE "/+$" "" T3K_API_DOMAIN "${T3K_API_DOMAIN}")
if (T3K_UPDATE_NOTICE STREQUAL "true")
    set(T3K_UPDATE_NOTICE 1)
else()
    set(T3K_UPDATE_NOTICE 0)
endif()
configure_file("${T3K_UI_DIR}/core/T3kConfig.h.in" "${CMAKE_BINARY_DIR}/t3k_ui/T3kConfig.h" @ONLY)

file(GLOB_RECURSE T3K_UI_SOURCES CONFIGURE_DEPENDS
    "${T3K_UI_DIR}/core/*.cpp"    "${T3K_UI_DIR}/core/*.h"
    "${T3K_UI_DIR}/model/*.cpp"   "${T3K_UI_DIR}/model/*.h"
    "${T3K_UI_DIR}/backend/Backend.h"
    "${T3K_UI_DIR}/services/*.cpp" "${T3K_UI_DIR}/services/*.h"
    "${T3K_UI_DIR}/widgets/*.cpp" "${T3K_UI_DIR}/widgets/*.h"
    "${T3K_UI_DIR}/views/*.cpp"   "${T3K_UI_DIR}/views/*.h"
    "${T3K_UI_DIR}/views/*/*.cpp" "${T3K_UI_DIR}/views/*/*.h"
    # Third-party code carried in-tree (each with its licence alongside):
    # Nayuki's QR Code generator (MIT), for the sign-in screen's device code.
    "${T3K_UI_DIR}/vendor/*/*.cpp" "${T3K_UI_DIR}/vendor/*/*.hpp"
    # The amp-head module has impl files in plugin/src (unlike the other
    # header-only effect engines): input filter, tone stack, graphic EQ,
    # enhancer -- the NAM Amp block's four processors.
    "${T3K_UI_DIR}/../src/effects/amphead/*.cpp"
)

function(t3k_add_native_ui target)
    target_sources(${target} PRIVATE ${T3K_UI_SOURCES})
    # MinGW exe-size lever (T3K_MINGW_UI_OS): compile the UI TUs at -Os.
    # Source-file COMPILE_OPTIONS are appended after the directory flags,
    # so -Os overrides the Release -O3 for these files only. The audio-thread
    # DSP stays -O3: the amphead impl files the glob pulls in from
    # src/effects/amphead are excluded (they are the NAM Amp block's
    # processors), as is the testbed-only MockBackend surface. The JUCE
    # module targets keep their own flags (a per-module split would need
    # JUCE-internal targets; out of scope for this lever).
    if (T3K_MINGW_UI_OS AND WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(_t3k_ui_os_sources ${T3K_UI_SOURCES})
        list(FILTER _t3k_ui_os_sources EXCLUDE REGEX "amphead")
        set(_t3k_ui_os_options "-Os")
        if (T3K_MINGW_LTO)
            # Keep the -Os UI TUs OUT of the LTO pipeline: GCC 16's LTRANS
            # ICEs on -Os-optimized UI IL (binds_to_current_def_p,
            # symtab.cc:2611, first seen on SpectrumFeed.cpp). Plain -Os
            # objects link fine alongside the LTO'd rest of the program.
            list(APPEND _t3k_ui_os_options -fno-lto)
        endif()
        set_source_files_properties(${_t3k_ui_os_sources} PROPERTIES
            COMPILE_OPTIONS "${_t3k_ui_os_options}")
    endif()

    target_include_directories(${target} PRIVATE
        "${T3K_UI_DIR}"
        "${T3K_UI_DIR}/../include"
        # Per-effect engine dirs: ChainBlock.h includes the effect engines
        # bare ("Delay.h", "Compressor.h") from their per-effect subdirs --
        # the same dirs the plugin build adds (plugin/CMakeLists.txt ~L450f).
        "${T3K_UI_DIR}/../include/effects/delay"
        "${T3K_UI_DIR}/../include/effects/studio_delay"
        "${T3K_UI_DIR}/../include/effects/bbd_delay"
        "${T3K_UI_DIR}/../include/effects/overdrive"
        "${T3K_UI_DIR}/../include/effects/springreverb"
        "${T3K_UI_DIR}/../include/effects/spring"
        "${T3K_UI_DIR}/../include/effects/oceanreverb"
        "${T3K_UI_DIR}/../include/effects/fetcompressor"
        "${T3K_UI_DIR}/../include/effects/tapeecho"
        "${T3K_UI_DIR}/../include/effects/chorus"
        "${T3K_UI_DIR}/../include/effects/unimod"
        "${T3K_UI_DIR}/../include/effects/vibrato"
        "${T3K_UI_DIR}/../include/effects/phaser"
        "${T3K_UI_DIR}/../include/effects/autowah"
        # Stress-8: KnobScale.h (and the UI's Stress-8 readouts) include the
        # ranges/DSP headers bare -- the same dirs the plugin build adds
        # (plugin/CMakeLists.txt include/effects/stress8).
        "${T3K_UI_DIR}/../include/effects/stress8"
        # Amp Spring: the same bare-include contract (KnobScale.h's Amp Spring
        # readouts include AmpSpringRanges.h bare; ChainBlock.h pulls in
        # AmpSpringDSP.h -- the same dirs the plugin build adds).
        "${T3K_UI_DIR}/../include/effects/ampspring"
        # EP Tape: the same bare-include contract (ChainBlock.h pulls in
        # EpTapeDSP.h; ChainState.h reads EpTapeRanges.h -- the same dirs the
        # plugin build adds).
        "${T3K_UI_DIR}/../include/effects/eptape"
        "${T3K_UI_DIR}/../include/effects/rackdelay"
        "${T3K_UI_DIR}/../include/effects/rackreverb"
        "${T3K_UI_DIR}/../include/effects/retroreverb"
        # The RetroReverb 224/XL engine subdirs (circuit_control.hpp etc. live
        # in engine/; the xl graphs include it).
        "${T3K_UI_DIR}/../include/effects/retroreverb/engine"
        "${T3K_UI_DIR}/../include/effects/retroreverb/xl"
        # The StudioCompressor wrapper includes the multi-comp engine core bare
        # ("MultiCompDSP.hpp"), which pulls the dsp/ + hardware/ subdirs.
        "${T3K_UI_DIR}/../include/effects/studiocompressor"
        "${T3K_UI_DIR}/../include/effects/studiocompressor/engine"
        # The StudioReverb wrapper includes the srverb engine core bare
        # ("SREngineCore.hpp"); the header lives in src, not include/.
        "${T3K_UI_DIR}/../src/effects/studioreverb/engine"
        "${T3K_UI_DIR}/../include/effects/chorus"
        "${T3K_UI_DIR}/../include/effects/unimod"
        "${T3K_UI_DIR}/../include/effects/vibrato"
        "${T3K_UI_DIR}/../include/effects/phaser"
        "${T3K_UI_DIR}/../include/effects/autowah"
        "${T3K_UI_DIR}/../include/effects/tremolo"
        "${T3K_UI_DIR}/../include/effects/compressor"
        "${T3K_UI_DIR}/../include/effects/reverb"
        "${T3K_UI_DIR}/../include/effects/conv"
        "${T3K_UI_DIR}/../include/effects/cabinet"
        "${T3K_UI_DIR}/../include/effects/wave"
        "${T3K_UI_DIR}/../include/effects/volume"
        "${T3K_UI_DIR}/../include/effects/amphead"
        # ChainBlock.h -> NamEngine.h -> NAM/dsp.h: the UI needs NAM's
        # decls (and its header-only deps); the impl stays in plugin/src.
        "${T3K_UI_DIR}/../NeuralAmpModelerCore"
        "${T3K_UI_DIR}/../NeuralAmpModelerCore/Dependencies/eigen"
        "${T3K_UI_DIR}/../NeuralAmpModelerCore/Dependencies/nlohmann"
        # ChainDomain.h -> dsp/ResamplingContainer/... (matches plugin/CMakeLists L450f)
        "${T3K_UI_DIR}/../AudioDSPTools"
        "${T3K_UI_DIR}/../AudioDSPTools/dsp/ResamplingContainer/Dependencies"
        "${CMAKE_BINARY_DIR}/t3k_ui")
    target_link_libraries(${target} PRIVATE NativeUiAssets juce::juce_animation juce::juce_cryptography)
    # macOS: paint through a Metal-backed layer so each dirty rect is drawn
    # on its own. Plain CoreGraphics gets one merged rect per frame, so the
    # two meters ticking together would repaint the whole plate between them.
    target_compile_definitions(${target} PRIVATE
        $<$<PLATFORM_ID:Darwin>:JUCE_COREGRAPHICS_RENDER_WITH_MULTIPLE_PAINT_CALLS=1>)
    # iOS: sign-in is presented inside the app through
    # ASWebAuthenticationSession (services/WebAuth.mm; App Store Guideline 4
    # rejects a hand-off to Safari). The header is a no-op on every other
    # platform, so only iOS compiles the ObjC++ and links the framework. The
    # file is written for ARC, unlike JUCE's own ObjC++, and says so with an
    # #error if the flag goes missing.
    if (CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set(_t3k_webauth "${T3K_UI_DIR}/services/WebAuth.mm")
        target_sources(${target} PRIVATE "${_t3k_webauth}")
        set_source_files_properties("${_t3k_webauth}" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        find_library(T3K_AUTHENTICATION_SERVICES_FRAMEWORK AuthenticationServices)
        target_link_libraries(${target} PRIVATE ${T3K_AUTHENTICATION_SERVICES_FRAMEWORK})
    endif()
endfunction()
