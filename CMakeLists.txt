cmake_minimum_required(VERSION 3.22.1)

# Minimum macOS version the binaries will run on. Must be set BEFORE project(),
# otherwise CMake defaults it to the build machine's own macOS version and the
# app refuses to launch on anything older ("compatibility" dialog, e.g. built
# on macOS 15 -> won't open on Ventura 13). JUCE 9 supports back to 10.11;
# 10.15 covers the Intel slice, the arm64 slice is floored at 11.0 by the
# toolchain (Apple Silicon minimum). Overridable with
# -DCMAKE_OSX_DEPLOYMENT_TARGET=... ; harmless on non-Apple platforms.
# iOS builds share CMAKE_OSX_DEPLOYMENT_TARGET with macOS but need an iOS
# version number, so the 10.15 floor below would be nonsense there. T3K_IOS is
# the single switch the rest of the build reads; CMAKE_SYSTEM_NAME is set on
# the command line (-DCMAKE_SYSTEM_NAME=iOS) so it is already visible here,
# before project().
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(T3K_IOS TRUE)
endif()

if(T3K_IOS)
    # iOS 16 is the floor JUCE 9 / AVAudioSession are exercised against here,
    # and covers every iPad that can run this at all.
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL "")
        set(CMAKE_OSX_DEPLOYMENT_TARGET "16.0" CACHE STRING "Minimum iOS version" FORCE)
    endif()
elseif(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL "")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum macOS version" FORCE)
endif()

# Single source of truth for the plugin version (also read by
# plugin/CMakeLists.txt, the packaging scripts and CI). The file holds the
# full version, which may carry a pre-release stage: 0.0.14-beta,
# 0.0.14-beta.2, 0.0.14. T3K_VERSION_FULL is that string, shown in the UI and
# used in installer file names. T3K_VERSION is its numeric part, for
# everything that accepts numbers only (CMake, the plugin formats, the
# installers' version fields, App Store Connect).
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" T3K_VERSION_FULL)
string(STRIP "${T3K_VERSION_FULL}" T3K_VERSION_FULL)
string(REGEX REPLACE "-.*$" "" T3K_VERSION "${T3K_VERSION_FULL}")
# Reconfigure automatically when the VERSION file changes.
# Use an absolute path so it doesn't collide with plugin/CMakeLists.txt's
# ../VERSION entry if both ever end up in the same ninja graph.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

# C is required since JUCE 9 (lunasvg and other C dependencies).
project(TONE3000 VERSION ${T3K_VERSION} LANGUAGES C CXX)
add_compile_options(-fsigned-char)

# ---------------------------------------------------------------------------
# MinGW standalone exe-size levers (exe-size audit items). Default ON only
# for Windows + GNU (the MinGW standalone recipe), overridable; the Linux
# and MSVC paths stay OFF/untouched.
# Audit item 3 (--gc-sections) was measured and REVERTED: the compile-side
# -ffunction/-fdata-sections flags grew the exe (+299 KB) -- per-section
# overhead outweighed the dead code reclaimed. Items 1 (LTO) and 2 (UI -Os)
# survive; the -Os link shim is below and the standalone link flags are in
# plugin/CMakeLists.txt.
# ---------------------------------------------------------------------------
# Defaults: ON for the MinGW standalone recipe (WIN32 + GNU) -- both levers
# measured a net size win on the cross build (LTO -23.6%, UI -Os -3.5%,
# combined -25.3%) and are overridable with -DT3K_MINGW_LTO=OFF etc.
if (WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(T3K_MINGW_SIZE_DEFAULT ON)
else()
    set(T3K_MINGW_SIZE_DEFAULT OFF)
endif()
option(T3K_MINGW_LTO "Compile+link MinGW Windows builds with -flto (LTO)" ${T3K_MINGW_SIZE_DEFAULT})
option(T3K_MINGW_UI_OS "MinGW Windows builds: -Os on the plugin UI translation units (DSP stays -O3)" ${T3K_MINGW_SIZE_DEFAULT})
if (WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
if (T3K_MINGW_LTO)
    # Whole-program LTO across every target (JUCE modules, NAM, plugin)
    # via the directory COMPILE/LINK options; the link flag runs the LTO
    # plugin over the whole-archive'd NAM lib so its self-registering
    # static initializers (.init_array) survive. Single-partition -flto
    # (NOT -flto=auto). EffectTile's dtor is out-of-line (EffectTile.cpp)
    # so the -flto multiple-inheritance thunks dedup cleanly without
    # --allow-multiple-definition.
    add_compile_options(-flto)
    add_link_options(-flto)
endif()
if (T3K_MINGW_UI_OS)
    # GCC 16 MinGW -Os codegen references a phantom C4-mangled
    # std::string move-ctor (basic_string&&) that no libstdc++ exports
    # (only C1/C2 exist); -O3 inlines it so the baseline never hits this.
    # Alias C4 -> C1 so the -Os UI TUs link. C4 demangles identically to
    # C1 and the move behaves the same (wine smoke test passed).
    add_link_options("-Wl,--defsym=_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEC4EOS4_=_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEC1EOS4_")
endif()
endif()

# ccache compiler-launcher hook (default ON, 2026-12-05).
#
# A fresh per-wave build dir otherwise recompiles all ~2000 JUCE objects
# (~15-20 min at -j8) on every wave. Routing every compile through ccache
# lets those objects hit the shared machine cache (~/.cache/ccache, 10 GB)
# instead. Set here at the ROOT, BEFORE the CPM/JUCE/googletest
# add_subdirectory calls below and plugin//test/ subdirectories: CMake reads
# CMAKE_<LANG>_COMPILER_LAUNCHER when targets are created, so a hook placed
# after CPMAddPackage(JUCE) would miss every JUCE object. Directory scope
# propagates the variables into all fetched dependencies and subprojects.
#
# - Explicit -DCMAKE_CXX_COMPILER_LAUNCHER=.../-DCMAKE_C_COMPILER_LAUNCHER=...
#   on the command line wins (DEFINED check: never clobbered).
# - -DT3K_USE_CCACHE=OFF disables the hook fully.
# - MinGW cross builds (cmake/mingw-w64-x86_64.cmake) are covered too: the
#   toolchain file runs before this point but does not set the launcher, and
#   the host ccache hashes the cross compiler (x86_64-w64-mingw32-g++-posix)
#   correctly, so cross objects cache separately from native ones.
# - Only the launcher is hooked; ccache itself is optional (find_program).
#   Machines without ccache configure exactly as before.
option(T3K_USE_CCACHE "Use ccache as compiler launcher when available" ON)
if(T3K_USE_CCACHE)
    find_program(CCACHE_PROGRAM ccache)
    if(CCACHE_PROGRAM)
        if(NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
            set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
        endif()
        if(NOT DEFINED CMAKE_C_COMPILER_LAUNCHER)
            set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
        endif()
        message(STATUS "ccache launcher enabled: ${CCACHE_PROGRAM} (T3K_USE_CCACHE; -DT3K_USE_CCACHE=OFF to disable)")
    else()
        message(STATUS "ccache not found; compiling without a compiler launcher")
    endif()
endif()

# MinGW (Windows cross-compile): JUCE's `pointer_sized_uint` is 32-bit on this
# target, so juce_HashMap.h's (uint64)(pointer_sized_uint)key cast is a
# precision-losing hard error. -fpermissive downgrades it to a warning (the
# standard MinGW/JUCE workaround). Scoped to MinGW so native Linux/macOS
# builds are untouched.
if (CMAKE_SYSTEM_NAME STREQUAL "Windows" AND MINGW)
    add_compile_options(-fpermissive)
    # This MinGW's include chain makes JUCE's platform detection miss the
    # 64-bit case (pointer_sized_int falls to the 32-bit #else branch, so
    # sizeof(pointer_sized_int) != sizeof(void*) and the CRITICAL_SECTION
    # sanity check fails). Force JUCE's 64-bit type definitions. Same value
    # JUCE would set from _WIN64; harmless if its detection already works.
    add_compile_definitions(JUCE_64BIT=1)
endif()

# A toolchain file sets CMAKE_SYSTEM_NAME too late for the block above (it is
# only read at project()), so T3K_IOS would stay off, the 10.15 macOS floor
# would be forced into the cache and the desktop plugin formats would be
# built for iOS. Fail here with the fix rather than somewhere in the plugin.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT T3K_IOS)
    message(FATAL_ERROR "iOS: pass -DCMAKE_SYSTEM_NAME=iOS on the configure command line "
        "(or use the ios-simulator / ios-device presets); a toolchain file sets it too late "
        "for the deployment-target floor.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/libs)

# Windows: link the MSVC runtime statically (/MT). The plugin formats load
# into host processes we don't control and the installer ships no vc_redist,
# so a dynamically linked runtime fails on any machine without the VC++
# Redistributable installed ("MSVCP140.dll was not found", #129). Set before
# the CPM packages so every target in the tree links the same runtime;
# ignored on non-MSVC platforms.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Download CPM package manager
include(cmake/cpm.cmake) 

# Linux: FreeType is linked statically into every GUI binary instead of
# resolved from the host at load time (issue #181). JUCE's juce_graphics
# module asks pkg-config for the system `freetype2`, which makes the plugin
# .so import FreeType by SONAME. That fails inside hosts that bundle their
# own, older FreeType (the official Ardour / Mixbus builds ship a Debian-11
# era libfreetype.so.6 in /opt/<host>/lib): the vendored HarfBuzz FreeType
# glue in juce_graphics references the FreeType 2.13 COLRv1 API
# (FT_Get_Paint & co) whenever the build host's headers are >= 2.13, lilv
# opens LV2 libraries with RTLD_NOW, and the load dies with "undefined
# symbol: FT_Get_Paint". (The VST3 only survives because Ardour opens it
# RTLD_LAZY and no colour glyph is ever painted.) Pinning the library into
# the binary removes the dependency on whatever FreeType a host happens to
# carry, which is also what the Ardour maintainers require of plugins.
#
# Mechanism: JUCEModuleSupport's _juce_create_pkgconfig_target() returns
# early when `juce::pkgconfig_<module>_LINUX_DEPS` already exists, so the
# target is created here, before JUCE is added, as static FreeType plus the
# pkg-config fontconfig JUCE would otherwise have pulled in alongside it
# (fontconfig stays dynamic: it has to read the host's font configuration
# and only old, stable Fc* entry points are used). Any freetype spill-over
# from fontconfig's Requires.private is filtered out so neither the system
# headers nor -lfreetype can reach the link. The library is built with no
# external dependencies (internal zlib, no PNG/Brotli/bzip2/HarfBuzz: the
# fonts are embedded TTFs), PIC so it links into the plugin modules, and
# with FreeType's own hidden visibility so no FT_* symbol is exported from
# our .so into the host process. 2.13.3 is the bug-fix successor of the
# 2.13.2 the ubuntu-24.04 CI image was already building against, so glyph
# rendering is unchanged. Desktop Linux only: HEADLESS builds take the
# find_package(JUCE) route and macOS / Windows / iOS never touch FreeType.
if (UNIX AND NOT APPLE AND NOT HEADLESS)
    CPMAddPackage(
        NAME freetype
        GITHUB_REPOSITORY freetype/freetype
        GIT_TAG VER-2-13-3
        VERSION 2.13.3
        SOURCE_DIR ${LIB_DIR}/freetype
        EXCLUDE_FROM_ALL YES
        OPTIONS
            "FT_DISABLE_ZLIB ON"
            "FT_DISABLE_BZIP2 ON"
            "FT_DISABLE_PNG ON"
            "FT_DISABLE_HARFBUZZ ON"
            "FT_DISABLE_BROTLI ON"
            "SKIP_INSTALL_ALL ON"
    )
    if (NOT TARGET freetype)
        message(FATAL_ERROR "T3K_STATIC_FREETYPE: the freetype target was not created by "
            "${LIB_DIR}/freetype; its CMake layout likely changed. Update the "
            "package block in CMakeLists.txt.")
    endif()
    set_target_properties(freetype PROPERTIES POSITION_INDEPENDENT_CODE ON)

    find_package(PkgConfig REQUIRED)
    pkg_check_modules(T3K_FONTCONFIG REQUIRED fontconfig)
    list(FILTER T3K_FONTCONFIG_LINK_LIBRARIES EXCLUDE REGEX "freetype")
    list(FILTER T3K_FONTCONFIG_INCLUDE_DIRS EXCLUDE REGEX "freetype")

    add_library(pkgconfig_juce_graphics_LINUX_DEPS INTERFACE)
    add_library(juce::pkgconfig_juce_graphics_LINUX_DEPS ALIAS pkgconfig_juce_graphics_LINUX_DEPS)
    target_link_libraries(pkgconfig_juce_graphics_LINUX_DEPS INTERFACE
        freetype
        ${T3K_FONTCONFIG_LINK_LIBRARIES})
    target_include_directories(pkgconfig_juce_graphics_LINUX_DEPS INTERFACE
        ${T3K_FONTCONFIG_INCLUDE_DIRS})
    target_compile_options(pkgconfig_juce_graphics_LINUX_DEPS INTERFACE
        ${T3K_FONTCONFIG_CFLAGS_OTHER})
    # FreeType's own FT_EXPORT macro stamps every API function with
    # visibility("default") (public-macros.h), overriding the hidden preset,
    # so left alone the plugin .so would re-export all ~150 FT_* symbols as
    # preemptible. In a host that already carries a FreeType, the dynamic
    # linker resolves a dlopen'd library's preemptible references against the
    # global scope first: our calls would bind to the host's copy for every
    # symbol it has and to our own for the rest, mixing two implementations
    # on one FT_Library. --exclude-libs makes the archive's symbols local in
    # each binary that links it, so they are neither exported nor preempted.
    target_link_options(pkgconfig_juce_graphics_LINUX_DEPS INTERFACE
        ${T3K_FONTCONFIG_LDFLAGS_OTHER}
        "LINKER:--exclude-libs,libfreetype.a")
    message(STATUS "FreeType 2.13.3 linked statically into the Linux GUI targets (fontconfig stays dynamic)")
endif()

# Download JUCE using CPM
CPMAddPackage(
    NAME JUCE
    GIT_TAG 9.0.7
    VERSION 9.0.7
    GITHUB_REPOSITORY juce-framework/JUCE
    SOURCE_DIR ${LIB_DIR}/juce
)

# The vst3_helper MinGW link gap (CoCreateGuid / uuid.dll) is patched directly in
# libs/juce/extras/Build/CMake/juce_vst3_helper/CMakeLists.txt (T3K_MINGW_VST3HELPER_UUID
# marker). It is applied there as a real CMake block, not via a [=[ ]=] string patch
# here, because CMake 4.x mis-parses if/endif embedded in escaped-bracket strings and
# that corrupts the rest of this file's block structure.

# JUCE source patches (idempotent, configure time; JUCE lives in the
# gitignored libs/). Reconfiguring skips applied patches, and incompatible
# JUCE source changes fail loudly.

# Ardour can supply an NSS curl with no usable default trust roots (#279).
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Git REQUIRED)
    set(_juce_nss_patch "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/juce-linux-nss-ca-fallback.patch")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_juce_nss_patch}")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change --reverse --check "${_juce_nss_patch}"
        WORKING_DIRECTORY "${LIB_DIR}/juce"
        RESULT_VARIABLE _juce_nss_already_applied
        ERROR_QUIET
    )
    if (NOT _juce_nss_already_applied STREQUAL "0")
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change "${_juce_nss_patch}"
            WORKING_DIRECTORY "${LIB_DIR}/juce"
            COMMAND_ERROR_IS_FATAL ANY
        )
    endif()
endif()

# iOS: the explicit-rate shortcut skips the normal scan's final rate
# negotiation/readback. Pimpl starts at 44.1 kHz, so a 48 kHz USB route can
# leave updateAvailableBufferSizes using a stale rate. Keep that final step
# while bypassing the slow scan (one negotiation instead of many).
set(_juce_ios_audio "${LIB_DIR}/juce/modules/juce_audio_devices/native/juce_Audio_ios.cpp")
# The patch only touches the iOS audio source (never compiled for Windows), and
# its idempotent marker check mis-fires in the full Windows cross-configure
# context; it is a no-op there, so skip it off-iOS.
if (NOT CMAKE_SYSTEM_NAME STREQUAL "Windows" AND EXISTS "${_juce_ios_audio}")
    file(READ "${_juce_ios_audio}" _juce_ios_audio_src)
    if (NOT _juce_ios_audio_src MATCHES "T3K_IOS_EXPLICIT_RATE_SYNC")
        set(_juce_ios_rate_old
[=[            availableSampleRates = Array<double> (iOSExplicitSampleRates);
            return;]=])
        set(_juce_ios_rate_new
[=[            availableSampleRates = Array<double> (iOSExplicitSampleRates);
            // T3K_IOS_EXPLICIT_RATE_SYNC: buffer durations need the actual
            // negotiated rate, just as in the normal rate-discovery path.
            sampleRate = trySampleRate (sampleRate);
            return;]=])
        string(REPLACE "${_juce_ios_rate_old}" "${_juce_ios_rate_new}"
            _juce_ios_audio_src "${_juce_ios_audio_src}")
        if (NOT _juce_ios_audio_src MATCHES "T3K_IOS_EXPLICIT_RATE_SYNC")
            message(FATAL_ERROR "T3K_IOS_EXPLICIT_RATE_SYNC: JUCE source layout changed; update the patch anchor.")
        endif()
        file(WRITE "${_juce_ios_audio}" "${_juce_ios_audio_src}")
        message(STATUS "Patched JUCE iOS audio: synchronize explicit sample rate before buffer setup")
    endif()
endif()

# Linux: a host-exported LD_LIBRARY_PATH (Ardour bundle) makes the browser from Process::openDocument load the host's libs and die (#276).
set(_juce_files_linux "${LIB_DIR}/juce/modules/juce_core/native/juce_Files_linux.cpp")
file(READ "${_juce_files_linux}" _juce_files_linux_src)
if (NOT _juce_files_linux_src MATCHES "T3K_OPEN_WITHOUT_HOST_LIBS")
    string(REPLACE "    const auto cpid = fork();" [=[    // T3K_OPEN_WITHOUT_HOST_LIBS
    std::vector<char*> env;
    for (auto** e = environ; *e != nullptr; ++e)
        if (strncmp (*e, "LD_LIBRARY_PATH=", 16) != 0)
            env.push_back (*e);
    env.push_back (nullptr);

    const auto cpid = fork();]=] _juce_files_linux_src "${_juce_files_linux_src}")
    string(REPLACE "execv (argv[0], (char**) argv);" "execve (argv[0], (char**) argv, env.data());"
        _juce_files_linux_src "${_juce_files_linux_src}")
    if (NOT _juce_files_linux_src MATCHES "T3K_OPEN_WITHOUT_HOST_LIBS" OR NOT _juce_files_linux_src MATCHES "execve")
        message(FATAL_ERROR "T3K_OPEN_WITHOUT_HOST_LIBS: JUCE source layout changed; update the patch anchor.")
    endif()
    file(WRITE "${_juce_files_linux}" "${_juce_files_linux_src}")
endif()

# T3K_MINGW_NO_ERROR: JUCE's juce_TargetPlatform.h hard-#errors on MinGW
# (`#ifdef __MINGW32__` / `#error "MinGW is not supported..."`), but this repo
# cross-compiles the Windows standalone/VST3 with MinGW-w64 (see
# plugin/CMakeLists.txt [MINW-CROSS]: explicit import-lib linking + static
# runtime, and src/MingwComCompat.cpp for the __uuidof gap). JUCE ships real
# __MINGW32__ code paths in ~19 files, so the guard is over-broad. Neutralise
# the #error (turn it into a comment) so the MinGW cross-build compiles.
# Idempotent configure-time patch, same rationale as the patches above; applied
# on every platform (harmless off-Windows, keeps the libs/juce tree identical).
set(_juce_tp "${LIB_DIR}/juce/modules/juce_core/system/juce_TargetPlatform.h")
if (EXISTS "${_juce_tp}")
    file(READ "${_juce_tp}" _juce_tp_src)
    if (NOT _juce_tp_src MATCHES "T3K_MINGW_NO_ERROR")
        string(REPLACE
[=[#error "MinGW is not supported. Please use an alternative compiler."]=]
[=[// T3K_MINGW_NO_ERROR: MinGW is a supported cross-compile target in this repo (see src/MingwComCompat.cpp + the MINW-CROSS link section); JUCE's #error guard is over-broad.]=]
        _juce_tp_src "${_juce_tp_src}")
        if (NOT _juce_tp_src MATCHES "T3K_MINGW_NO_ERROR")
            message(FATAL_ERROR
                "T3K_MINGW_NO_ERROR: failed to patch ${_juce_tp}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchor in CMakeLists.txt.")
        endif()
        file(WRITE "${_juce_tp}" "${_juce_tp_src}")
        message(STATUS "Patched JUCE TargetPlatform: MinGW #error guard neutralised for the MinGW cross-compile")
    endif()
endif()

# T3K_MINGW_DWRITE_CRP: JUCE's DirectWrite path calls the 6-arg IDWriteFactory
# (base) CreateCustomRenderingParams. MinGW-w64's dwrite_3.h declares the derived
# IDWriteFactory3/4 with an 8-arg CreateCustomRenderingParams that HIDES the base
# 6-arg one, so the 6-arg call fails to resolve on MinGW. Route the call through
# the base IDWriteFactory (whose 6-arg method matches JUCE exactly) so the MinGW
# cross-compile builds. Idempotent (string FIND is literal; re-applies only while
# the unpatched call is present); harmless on other platforms (Windows-only TU).
set(_juce_d2d "${LIB_DIR}/juce/modules/juce_graphics/native/juce_Direct2DGraphicsContext_windows.cpp")
if (EXISTS "${_juce_d2d}")
    file(READ "${_juce_d2d}" _juce_d2d_src)
    string(FIND "${_juce_d2d_src}" "factory->CreateCustomRenderingParams (oldParams->GetGamma()," _juce_d2d_pos)
    if (_juce_d2d_pos GREATER -1)
        string(REPLACE
            "factory->CreateCustomRenderingParams (oldParams->GetGamma(),"
            "static_cast<IDWriteFactory*>(factory.get())->CreateCustomRenderingParams (oldParams->GetGamma(),"
            _juce_d2d_src "${_juce_d2d_src}")
        file(WRITE "${_juce_d2d}" "${_juce_d2d_src}")
        message(STATUS "Patched JUCE Direct2D: route CreateCustomRenderingParams to IDWriteFactory's 6-arg base method (MinGW dwrite hides it)")
    endif()
endif()

# T3K_MINGW_ASIO_SEH: JUCE's ASIO driver wraps COM calls in __try/__except (C SEH).
# This MinGW cross-compiler rejects SEH in C++, and MinGW's own crtdefs.h redefine
# __try/__except AFTER our -include'd shim, so the reliable, order-independent fix is
# to rewrite the two SEH blocks to equivalent if/else at the source level. Semantically
# equivalent for the cross-compile: the guarded bodies are COM calls reporting failure
# via HRESULT / a bool, not C++ exceptions. Idempotent (FIND is literal; re-applies only
# while the unpatched '__try' is present). Only JUCE's ASIO driver uses __try.
set(_juce_asio "${LIB_DIR}/juce/modules/juce_audio_devices/native/juce_ASIO_windows.cpp")
if (EXISTS "${_juce_asio}")
    file(READ "${_juce_asio}" _juce_asio_src)
    string(FIND "${_juce_asio_src}" "__try" _juce_asio_pos)
    if (_juce_asio_pos GREATER -1)
        string(REPLACE "__try" "if (true)" _juce_asio_src "${_juce_asio_src}")
        string(REPLACE "__except (EXCEPTION_EXECUTE_HANDLER)" "else" _juce_asio_src "${_juce_asio_src}")
        file(WRITE "${_juce_asio}" "${_juce_asio_src}")
        message(STATUS "Patched JUCE ASIO: neutralise C SEH __try/__except to if/else (MinGW C++ rejects SEH)")
    endif()
endif()

# T3K_MINGW_CSTRING: JUCE's juce_Memory.h calls memset() without including
# <cstring>. glibc's include chain pulls it in transitively so it builds on
# Linux; this MinGW-w64's chain does not, so the Windows cross-compile fails
# with "'memset' was not declared". Add the include. Harmless on every
# platform (cstring is standard; already transitively included elsewhere).
# Idempotent configure-time patch, same rationale as the patches above.
set(_juce_mem "${LIB_DIR}/juce/modules/juce_core/memory/juce_Memory.h")
if (EXISTS "${_juce_mem}")
    file(READ "${_juce_mem}" _juce_mem_src)
    if (NOT _juce_mem_src MATCHES "T3K_MINGW_CSTRING")
        string(REPLACE
[=[namespace juce
{]=]
[=[#include <cstring>  // T3K_MINGW_CSTRING: MinGW's include chain doesn't pull <cstring> in transitively (memset/size_t); harmless everywhere.

namespace juce
{]=]
        _juce_mem_src "${_juce_mem_src}")
        if (NOT _juce_mem_src MATCHES "T3K_MINGW_CSTRING")
            message(FATAL_ERROR
                "T3K_MINGW_CSTRING: failed to patch ${_juce_mem}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchor in CMakeLists.txt.")
        endif()
        file(WRITE "${_juce_mem}" "${_juce_mem_src}")
        message(STATUS "Patched JUCE Memory: added #include <cstring> (MinGW doesn't pull it in transitively; memset/size_t)")
    endif()
endif()

# T3K_MINGW_JUCE_PATCHES: apply the remaining MinGW-only JUCE header/source gaps
# (CaretPosition enum, __callback, __cpuid, NS_E_NO_MORE_SAMPLES,
# D2D1_SATURATION_PROP_SATURATION) via the idempotent CRLF-aware Python patcher.
# The cstring/permissive/JUCE_64BIT gaps above are inline; these five are
# multi-line or CRLF-anchored, so they live in script/mingw-patch.py.
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/script/mingw-patch.py")
    find_program(T3K_PYTHON3 NAMES python3 python)
    if (T3K_PYTHON3)
        execute_process(
            COMMAND "${T3K_PYTHON3}" "${CMAKE_CURRENT_SOURCE_DIR}/script/mingw-patch.py" "${CMAKE_CURRENT_SOURCE_DIR}"
            RESULT_VARIABLE _mingw_patch_rc
            OUTPUT_VARIABLE _mingw_patch_out
            ERROR_VARIABLE _mingw_patch_err)
        if (NOT _mingw_patch_rc EQUAL 0)
            message(FATAL_ERROR
                "T3K_MINGW_JUCE_PATCHES: script/mingw-patch.py failed (rc=${_mingw_patch_rc}). "
                "${_mingw_patch_err}")
        endif()
    else()
        message(WARNING "T3K_MINGW_JUCE_PATCHES: python3 not found; the MinGW JUCE header patches will not be applied - the Windows cross-compile may fail.")
    endif()
endif()

# StandaloneFilterWindow patches (idempotent; JUCE lives in gitignored libs/).
#
# T3K_NO_MUTE_BANNER: never show JUCE's native "Audio input is muted" strip.
# The plugin surfaces mute/feedback state in its own AppBanner; the native
# bar would double up and fight over window height.
#
# T3K_DARK_MUTE_BANNER: leftover restyle of that strip (kept so a missed hide
# patch doesn't flash the stock lightgoldenrodyellow bar). Harmless when hidden.
#
# T3K_AUDIO_SAFE_RESTORE: crash-safe restore of the saved audio device. A tiny
# sibling sentinel next to the settings file is created just before opening the
# saved device and cleared once a live device confirms the open
# (StandaloneAudioSettings::markAudioInitClean). If it's still present next
# launch, last open crashed and we boot on the default device instead.
set(_juce_standalone_h "${LIB_DIR}/juce/modules/juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h")
if (EXISTS "${_juce_standalone_h}")
    file(READ "${_juce_standalone_h}" _juce_standalone_src)
    # Preserve whatever line ending JUCE shipped with (CRLF on some checkouts).
    if (_juce_standalone_src MATCHES "\r\n")
        set(_juce_nl "\r\n")
    else()
        set(_juce_nl "\n")
    endif()

    if (NOT _juce_standalone_src MATCHES "T3K_NO_MUTE_BANNER")
        set(_juce_mute_banner_old
"        void inputMutedChanged (bool newInputMutedValue)
        {
            shouldShowNotification = newInputMutedValue;
            notification.setVisible (shouldShowNotification);")
        set(_juce_mute_banner_new
"        void inputMutedChanged (bool newInputMutedValue)
        {
            // T3K_NO_MUTE_BANNER: the muted-input state is surfaced by the
            // plugin's own AppBanner (\"input-muted\"), which
            // grows the window instead of overlaying the editor. Never show
            // JUCE's native strip so the two can't double up or fight over
            // the window height.
            ignoreUnused (newInputMutedValue);
            shouldShowNotification = false;
            notification.setVisible (shouldShowNotification);")
        string(REPLACE "\n" "${_juce_nl}" _juce_mute_banner_old "${_juce_mute_banner_old}")
        string(REPLACE "\n" "${_juce_nl}" _juce_mute_banner_new "${_juce_mute_banner_new}")
        string(REPLACE
            "${_juce_mute_banner_old}"
            "${_juce_mute_banner_new}"
            _juce_standalone_src "${_juce_standalone_src}")
        if (NOT _juce_standalone_src MATCHES "T3K_NO_MUTE_BANNER")
            message(FATAL_ERROR
                "T3K_NO_MUTE_BANNER: failed to patch ${_juce_standalone_h}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchors in CMakeLists.txt.")
        endif()
        set(_juce_standalone_dirty TRUE)
        message(STATUS "Patched JUCE StandaloneFilterWindow: hide native mute banner")
    endif()

    if (NOT _juce_standalone_src MATCHES "T3K_DARK_MUTE_BANNER")
        string(REPLACE
            "notification.setColour (Label::textColourId, Colours::black);"
            "notification.setColour (Label::textColourId, Colours::white); // T3K_DARK_MUTE_BANNER"
            _juce_standalone_src "${_juce_standalone_src}")
        string(REPLACE
            "g.setColour (Colours::darkgoldenrod);"
            "g.setColour (Colour (0xffffff00)); // T3K_DARK_MUTE_BANNER divider"
            _juce_standalone_src "${_juce_standalone_src}")
        string(REPLACE
            "g.setColour (Colours::lightgoldenrodyellow);"
            "g.setColour (Colours::black); // T3K_DARK_MUTE_BANNER background"
            _juce_standalone_src "${_juce_standalone_src}")
        if (NOT _juce_standalone_src MATCHES "T3K_DARK_MUTE_BANNER")
            message(FATAL_ERROR
                "T3K_DARK_MUTE_BANNER: failed to patch ${_juce_standalone_h}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchors in CMakeLists.txt.")
        endif()
        set(_juce_standalone_dirty TRUE)
        message(STATUS "Patched JUCE StandaloneFilterWindow: dark mute-warning banner")
    endif()

    if (NOT _juce_standalone_src MATCHES "T3K_AUDIO_SAFE_RESTORE")
        set(_juce_sentinel_method
"    void valueChanged (Value& value) override            { muteInput = (bool) value.getValue(); }

    // T3K_AUDIO_SAFE_RESTORE: sentinel file dropped just before opening the
    // saved audio device and cleared once a live device confirms the open
    // survived. If it's still present next launch, the last open crashed (see
    // reloadAudioDeviceState) and we boot on the default device instead. Its
    // own tiny file next to the settings store, never the multi-MB store
    // itself. Empty File() when settings aren't a PropertiesFile.
    File getAudioOpenSentinelFile() const
    {
        if (auto* pf = dynamic_cast<PropertiesFile*> (settings.get()))
            return pf->getFile().getSiblingFile (\"TONE3000-audio-open.tmp\");

        return {};
    }")
        # Normalize the replacement's newlines to match the file.
        string(REPLACE "\n" "${_juce_nl}" _juce_sentinel_method "${_juce_sentinel_method}")
        string(REPLACE
            "    void valueChanged (Value& value) override            { muteInput = (bool) value.getValue(); }"
            "${_juce_sentinel_method}"
            _juce_standalone_src "${_juce_standalone_src}")

        set(_juce_sentinel_reload_old
"            savedState = settings->getXmlValue (\"audioSetup\");

           #if ! (JUCE_IOS || JUCE_ANDROID)
            shouldMuteInput.setValue (settings->getBoolValue (\"shouldMuteInput\", true));
           #endif")
        set(_juce_sentinel_reload_new
"            savedState = settings->getXmlValue (\"audioSetup\");

            // T3K_AUDIO_SAFE_RESTORE: if the sentinel from last launch is still
            // here, opening the saved device crashed (e.g. a mic + Bluetooth
            // output CoreAudio aggregate whose combiner JUCE can crash tearing
            // down when the BT device churns at startup). Boot clean on the
            // default device; a clean run overwrites \"audioSetup\" on exit.
            const auto sentinel = getAudioOpenSentinelFile();
            if (sentinel != File() && sentinel.existsAsFile())
                savedState.reset();
            if (sentinel != File())
                sentinel.create();

           #if ! (JUCE_IOS || JUCE_ANDROID)
            shouldMuteInput.setValue (settings->getBoolValue (\"shouldMuteInput\", true));
           #endif")
        string(REPLACE "\n" "${_juce_nl}" _juce_sentinel_reload_old "${_juce_sentinel_reload_old}")
        string(REPLACE "\n" "${_juce_nl}" _juce_sentinel_reload_new "${_juce_sentinel_reload_new}")
        string(REPLACE
            "${_juce_sentinel_reload_old}"
            "${_juce_sentinel_reload_new}"
            _juce_standalone_src "${_juce_standalone_src}")

        if (NOT _juce_standalone_src MATCHES "T3K_AUDIO_SAFE_RESTORE")
            message(FATAL_ERROR
                "T3K_AUDIO_SAFE_RESTORE: failed to patch ${_juce_standalone_h}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchors in CMakeLists.txt.")
        endif()
        set(_juce_standalone_dirty TRUE)
        message(STATUS "Patched JUCE StandaloneFilterWindow: crash-safe audio device restore")
    endif()

    if (_juce_standalone_dirty)
        file(WRITE "${_juce_standalone_h}" "${_juce_standalone_src}")
    endif()
endif()

# T3K_SETTINGS_IN_APP_FOLDER: keep the standalone app's settings file inside
# the app's own per-user data folder on every platform. Stock JUCE drops
# TONE3000.settings loose into the shared config root (~/.config on Linux,
# ~/Library/Application Support on macOS; Windows already resolves to
# %APPDATA%/TONE3000 and is unchanged). Linux resolves through
# userApplicationDataDirectory so XDG_CONFIG_HOME is honoured, the same root
# as presets and logs. The processor's own machine-wide
# store in the same folder is named preferences.settings (see
# ProcessorState.cpp), so the two files cannot collide. Idempotent
# configure-time patch, same rationale as the patches above.
set(_juce_standalone_cpp "${LIB_DIR}/juce/modules/juce_audio_plugin_client/juce_audio_plugin_client_Standalone.cpp")
if (EXISTS "${_juce_standalone_cpp}")
    file(READ "${_juce_standalone_cpp}" _juce_standalone_cpp_src)
    if (NOT _juce_standalone_cpp_src MATCHES "T3K_SETTINGS_IN_APP_FOLDER")
        if (_juce_standalone_cpp_src MATCHES "\r\n")
            set(_juce_nl "\r\n")
        else()
            set(_juce_nl "\n")
        endif()
        set(_juce_settings_folder_old
[=[       #if JUCE_LINUX || JUCE_BSD
        options.folderName          = "~/.config";
       #else
        options.folderName          = "";
       #endif]=])
        set(_juce_settings_folder_new
[=[        // T3K_SETTINGS_IN_APP_FOLDER: keep the settings file inside the
        // app's own data folder instead of loose in the shared config root
        // (~/.config/<App>.settings on Linux, ~/Library/Application
        // Support/<App>.settings on macOS). Linux resolves through
        // userApplicationDataDirectory so XDG_CONFIG_HOME is honoured.
       #if JUCE_LINUX || JUCE_BSD
        options.folderName          = File::getSpecialLocation (File::userApplicationDataDirectory)
                                          .getChildFile (options.applicationName)
                                          .getFullPathName();
       #else
        options.folderName          = options.applicationName;
       #endif]=])
        string(REPLACE "\n" "${_juce_nl}" _juce_settings_folder_old "${_juce_settings_folder_old}")
        string(REPLACE "\n" "${_juce_nl}" _juce_settings_folder_new "${_juce_settings_folder_new}")
        string(REPLACE "${_juce_settings_folder_old}" "${_juce_settings_folder_new}" _juce_standalone_cpp_src "${_juce_standalone_cpp_src}")
        if (NOT _juce_standalone_cpp_src MATCHES "T3K_SETTINGS_IN_APP_FOLDER")
            message(FATAL_ERROR
                "T3K_SETTINGS_IN_APP_FOLDER: failed to patch ${_juce_standalone_cpp}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchors in CMakeLists.txt.")
        endif()
        file(WRITE "${_juce_standalone_cpp}" "${_juce_standalone_cpp_src}")
        message(STATUS "Patched JUCE StandaloneFilterApp: settings file kept inside the app data folder")
    endif()
endif()

# T3K_AUDIO_DEFAULT_SETUP: the default sample rate for an unset (0) request
# in AudioDeviceManager::setAudioDeviceSetup. JUCE 9.0.3 resolves a 0 rate /
# buffer to device defaults again (9.0.1 fed the 0 to findNearestValue and
# opened at the device minimum, a 16-sample ALSA period the chain could not
# survive), but its default rate is "whatever the device is at now, else
# 44.1 kHz", and that "current" rate is taken on trust. A device that is
# not yet open, or reports a rate outside its own list, then lands wherever
# findNearestValue(44100) falls, which can be below 44.1 kHz. Prefer the
# lowest rate at or above 44.1 kHz instead, falling back to nearest 48 kHz
# (the rate the chains run at); the buffer default is the device's own, as
# upstream. Idempotent configure-time patch, same rationale as the patches
# above. Cross-platform file, so this applies everywhere.
set(_juce_adm_cpp "${LIB_DIR}/juce/modules/juce_audio_devices/audio_io/juce_AudioDeviceManager.cpp")
if (EXISTS "${_juce_adm_cpp}")
    file(READ "${_juce_adm_cpp}" _juce_adm_src)
    if (NOT _juce_adm_src MATCHES "T3K_AUDIO_DEFAULT_SETUP")
        set(_juce_adm_old
[=[static double getDefaultRequestedSampleRate (AudioIODevice& device)
{
    if (const auto current = device.getCurrentSampleRate(); current > 0.0)
        return current;

    return 44100.0;
}]=])
        set(_juce_adm_new
[=[static double getDefaultRequestedSampleRate (AudioIODevice& device)
{
    // T3K_AUDIO_DEFAULT_SETUP: only trust the current rate when the device
    // lists it; otherwise the lowest rate at or above 44.1 kHz, else the
    // caller's findNearestValue settles 48 kHz to the closest available.
    const auto rates = device.getAvailableSampleRates();

    if (const auto current = device.getCurrentSampleRate();
        current > 0.0 && rates.contains (current))
        return current;

    double lowestAbove44 = 0.0;

    for (const auto sr : rates)
        if (sr >= 44100.0 && (lowestAbove44 < 1.0 || sr < lowestAbove44))
            lowestAbove44 = sr;

    return lowestAbove44 > 0.0 ? lowestAbove44 : 48000.0;
}]=])
        string(REPLACE "${_juce_adm_old}" "${_juce_adm_new}" _juce_adm_src "${_juce_adm_src}")
        if (NOT _juce_adm_src MATCHES "T3K_AUDIO_DEFAULT_SETUP")
            message(FATAL_ERROR
                "T3K_AUDIO_DEFAULT_SETUP: failed to patch ${_juce_adm_cpp}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchors in CMakeLists.txt.")
        endif()
        file(WRITE "${_juce_adm_cpp}" "${_juce_adm_src}")
        message(STATUS "Patched JUCE AudioDeviceManager: unset sample rate request prefers 44.1 kHz and up, then 48 kHz")
    endif()
endif()

# T3K_CALLBACK_ENFORCER_NULL_SAFE: CallbackMaxSizeEnforcer sizes its stored
# channel vectors from the device's active-channel bitsets in
# audioDeviceAboutToStart, but only fills in the number of channels the
# device actually passes to each callback, then forwards the *vector's full
# size* to the inner callback (AudioProcessorPlayer) regardless. If a
# device's bitsets and channel counts ever disagree - JUCE 9.0.3 fixed the
# ALSA case (the input request is widened to the hardware floor before the
# callback array is built), but any other AudioIODevice backend with the
# same class of mismatch is still exposed - the tail of those vectors still
# holds the null pointers std::vector::resize() default-constructed, and
# gets forwarded as if they were real channels: AudioProcessorPlayer memcpys
# from them unconditionally, and LevelMeter::updateLevel dereferences them
# unconditionally too. jassert catches the mismatch in a debug build; a
# Release build (jassert compiles out) passes the nulls straight through and
# crashes on the read. AudioIODeviceCallback's own docs say a channel pointer
# may legitimately be null, so both call sites need to tolerate it as well as
# forwarding the correct (filled-in) count. Fix from upstream JUCE PR
# https://github.com/juce-framework/JUCE/pull/1708 (unmerged as of this
# writing); drop this patch once it lands. Idempotent configure-time patch,
# same rationale as the patches above. Cross-platform file, so this applies
# everywhere.
set(_juce_adm_cpp2 "${LIB_DIR}/juce/modules/juce_audio_devices/audio_io/juce_AudioDeviceManager.cpp")
if (EXISTS "${_juce_adm_cpp2}")
    file(READ "${_juce_adm_cpp2}" _juce_adm_src2)
    if (NOT _juce_adm_src2 MATCHES "T3K_CALLBACK_ENFORCER_NULL_SAFE")
        set(_juce_adm_old2
[=[    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                           [[maybe_unused]] int numInputChannels,
                                           float* const* outputChannelData,
                                           [[maybe_unused]] int numOutputChannels,
                                           int numSamples,
                                           const AudioIODeviceCallbackContext& context) override
    {
        jassert ((int) storedInputChannels.size()  == numInputChannels);
        jassert ((int) storedOutputChannels.size() == numOutputChannels);

        int position = 0;

        while (position < numSamples)
        {
            const auto blockLength = jmin (maximumSize, numSamples - position);

            const auto addOffset = [position] (auto ptr) { return ptr + position; };
            std::transform (inputChannelData,  inputChannelData  + numInputChannels,  storedInputChannels .begin(), addOffset);
            std::transform (outputChannelData, outputChannelData + numOutputChannels, storedOutputChannels.begin(), addOffset);

            inner.audioDeviceIOCallbackWithContext (storedInputChannels.data(),
                                                    (int) storedInputChannels.size(),
                                                    storedOutputChannels.data(),
                                                    (int) storedOutputChannels.size(),
                                                    blockLength,
                                                    context);

            position += blockLength;
        }
    }]=])
        set(_juce_adm_new2
[=[    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                           int numInputChannels,
                                           float* const* outputChannelData,
                                           int numOutputChannels,
                                           int numSamples,
                                           const AudioIODeviceCallbackContext& context) override
    {
        jassert ((int) storedInputChannels.size()  == numInputChannels);
        jassert ((int) storedOutputChannels.size() == numOutputChannels);

        // T3K_CALLBACK_ENFORCER_NULL_SAFE: a device whose active-channel
        // bitsets disagree with the channel arrays it passes here leaves the
        // tail of the stored vectors holding the null pointers resize()
        // default-constructed, so forward the number of channels actually
        // filled in below, not the vectors' full size.
        const auto numIns  = jmin ((int) storedInputChannels.size(),  numInputChannels);
        const auto numOuts = jmin ((int) storedOutputChannels.size(), numOutputChannels);

        int position = 0;

        while (position < numSamples)
        {
            const auto blockLength = jmin (maximumSize, numSamples - position);

            const auto addOffset = [position] (auto ptr) { return ptr + position; };
            std::transform (inputChannelData,  inputChannelData  + numIns,  storedInputChannels .begin(), addOffset);
            std::transform (outputChannelData, outputChannelData + numOuts, storedOutputChannels.begin(), addOffset);

            inner.audioDeviceIOCallbackWithContext (storedInputChannels.data(),
                                                    numIns,
                                                    storedOutputChannels.data(),
                                                    numOuts,
                                                    blockLength,
                                                    context);

            position += blockLength;
        }
    }]=])
        string(REPLACE "${_juce_adm_old2}" "${_juce_adm_new2}" _juce_adm_src2 "${_juce_adm_src2}")

        set(_juce_adm_old2b
[=[            for (int i = 0; i < numChannels; ++i)
                s += std::abs (channelData[i][j]);]=])
        set(_juce_adm_new2b
[=[            // T3K_CALLBACK_ENFORCER_NULL_SAFE: a channel not specified in
            // AudioIODevice::open() is passed as a null pointer, as
            // documented by AudioIODeviceCallback.
            for (int i = 0; i < numChannels; ++i)
                if (auto* channel = channelData[i])
                    s += std::abs (channel[j]);]=])
        string(REPLACE "${_juce_adm_old2b}" "${_juce_adm_new2b}" _juce_adm_src2 "${_juce_adm_src2}")

        if (NOT _juce_adm_src2 MATCHES "T3K_CALLBACK_ENFORCER_NULL_SAFE")
            message(FATAL_ERROR
                "T3K_CALLBACK_ENFORCER_NULL_SAFE: failed to patch ${_juce_adm_cpp2}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchors in CMakeLists.txt.")
        endif()
        file(WRITE "${_juce_adm_cpp2}" "${_juce_adm_src2}")
        message(STATUS "Patched JUCE AudioDeviceManager: CallbackMaxSizeEnforcer/LevelMeter tolerate null/short channel arrays")
    endif()
endif()

# T3K_ZOOM_TOGGLE: make the standalone window's native zoom button ("+", the
# green traffic light) a real toggle: first click grows the window to the
# editor's maximum scale, second click restores the pre-zoom size. Stock JUCE
# already has this shape in windowWillUseStandardFrame, but three bugs keep it
# from ever toggling back: it reads max size / fixed aspect straight off the
# peer constrainer (the standalone's DecoratorConstrainer only applies those
# inside checkBounds, so it sees "unlimited" and zooms to the whole screen),
# it compares the window *frame* against the *content* bounds (always off by
# the title bar), and it uses exact float equality. Route the frame through
# constrainRect (the same pass AppKit resizing uses) and compare sizes with
# tolerance instead. The zoomed frame keeps the window's top-left corner and
# is clamped on-screen.
set(_juce_peer_mm "${LIB_DIR}/juce/modules/juce_gui_basics/native/juce_NSViewComponentPeer_mac.mm")
if (EXISTS "${_juce_peer_mm}")
    file(READ "${_juce_peer_mm}" _juce_peer_src)
    if (NOT _juce_peer_src MATCHES "T3K_ZOOM_TOGGLE")
        set(_juce_zoom_old
[=[                if (auto* constrainer = owner->getConstrainer())
                {
                    if (auto* screen = [window screen])
                    {
                        const auto safeScreenBounds = convertToRectFloat (flippedScreenRect (owner->hasNativeTitleBar() ? r : [screen visibleFrame]));
                        const auto originalBounds = owner->getFrameSize().addedTo (owner->getComponent().getScreenBounds()).toFloat();
                        const auto expanded = originalBounds.withWidth  ((float) constrainer->getMaximumWidth())
                                                            .withHeight ((float) constrainer->getMaximumHeight());
                        const auto constrained = expanded.constrainedWithin (safeScreenBounds);

                        return flippedScreenRect (makeCGRect ([&]
                                                              {
                                                                  if (constrained == owner->getBounds().toFloat())
                                                                      return owner->lastSizeBeforeZoom.toFloat();

                                                                  owner->lastSizeBeforeZoom = owner->getBounds().toFloat();
                                                                  return constrained;
                                                              }()));
                    }
                }]=])
        set(_juce_zoom_new
[=[                // T3K_ZOOM_TOGGLE (see CMakeLists patch comment)
                if (owner->getConstrainer() != nullptr)
                {
                    const auto currentFrame = [window frame];

                    // Grow around the window's own top-left corner, then let
                    // the real constrainer pass shape it (max size, fixed
                    // aspect ratio, title-bar border).
                    NSRect desired = r;
                    desired.origin.x = currentFrame.origin.x;
                    desired.origin.y = NSMaxY (currentFrame) - desired.size.height;
                    auto standardFrame = owner->constrainRect (desired);
                    standardFrame.origin.y = NSMaxY (currentFrame) - standardFrame.size.height;
                    standardFrame.origin.x = std::max (r.origin.x, std::min (standardFrame.origin.x, NSMaxX (r) - standardFrame.size.width));
                    standardFrame.origin.y = std::max (r.origin.y, std::min (standardFrame.origin.y, NSMaxY (r) - standardFrame.size.height));

                    const auto alreadyZoomed = std::abs (currentFrame.size.width  - standardFrame.size.width)  < 2.0
                                            && std::abs (currentFrame.size.height - standardFrame.size.height) < 2.0;

                    if (alreadyZoomed && ! owner->lastSizeBeforeZoom.isEmpty())
                        return flippedScreenRect (makeCGRect (owner->getFrameSize()
                                                                  .addedTo (owner->lastSizeBeforeZoom.toNearestInt())
                                                                  .toFloat()));

                    owner->lastSizeBeforeZoom = owner->getBounds().toFloat();
                    return standardFrame;
                }]=])
        string(REPLACE "${_juce_zoom_old}" "${_juce_zoom_new}" _juce_peer_src "${_juce_peer_src}")
        if (NOT _juce_peer_src MATCHES "T3K_ZOOM_TOGGLE")
            message(FATAL_ERROR
                "T3K_ZOOM_TOGGLE: failed to patch ${_juce_peer_mm}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchors in CMakeLists.txt.")
        endif()
        file(WRITE "${_juce_peer_mm}" "${_juce_peer_src}")
        message(STATUS "Patched JUCE NSViewComponentPeer: toggling zoom button")
    endif()
endif()

# T3K_UIA_ANNOUNCE: stop Windows users with no screen reader hearing a
# synthetic voice from the plugin. Stock JUCE implements
# AccessibilityHandler::postAnnouncement on Windows by speaking the text
# itself through SAPI (ISpVoice::Speak, in-process, default system voice)
# whenever UiaClientsAreListening() || SPI_GETSCREENREADER is true.
# UiaClientsAreListening() is machine-wide and flips on as soon as *any*
# process registers a UI Automation event handler (Chromium/Electron apps,
# Magnifier, Game Bar, overlays, ...) and stays on until that process exits,
# so with Narrator off the plugin would still start reading browser results
# ("12 tones, page 1 of 3") out loud mid-session, until the next reboot.
# Raise a UIA notification event (UiaRaiseNotificationEvent, Windows 10
# 1709+, resolved at runtime) on the focused element instead: a real screen
# reader (Narrator, NVDA, JAWS) speaks it in its own voice and nothing speaks
# when none is running. Idempotent configure-time patch, same rationale as
# the patches above; applied on every platform (the file only compiles on
# Windows, patching it elsewhere is harmless and keeps libs/juce identical).
set(_juce_a11y_win_cpp "${LIB_DIR}/juce/modules/juce_gui_basics/native/accessibility/juce_Accessibility_windows.cpp")
if (EXISTS "${_juce_a11y_win_cpp}")
    file(READ "${_juce_a11y_win_cpp}" _juce_a11y_win_src)
    if (NOT _juce_a11y_win_src MATCHES "T3K_UIA_ANNOUNCE")
        if (_juce_a11y_win_src MATCHES "\r\n")
            set(_juce_nl "\r\n")
        else()
            set(_juce_nl "\n")
        endif()
        set(_juce_a11y_announce_old
[=[void AccessibilityHandler::postAnnouncement (const String& announcementString, AnnouncementPriority priority)
{
    if (! areAnyAccessibilityClientsActive())
        return;

    if (auto* sharedVoice = SpVoiceWrapper::getInstance())
    {
        auto voicePriority = [priority]
        {
            switch (priority)
            {
                case AnnouncementPriority::low:    return SPVPRI_OVER;
                case AnnouncementPriority::medium: return SPVPRI_NORMAL;
                case AnnouncementPriority::high:   return SPVPRI_ALERT;
            }

            jassertfalse;
            return SPVPRI_OVER;
        }();

        sharedVoice->voice->SetPriority (voicePriority);
        sharedVoice->voice->Speak (announcementString.toWideCharPointer(), SPF_ASYNC, nullptr);
    }
}]=])
        set(_juce_a11y_announce_new
[=[// T3K_UIA_ANNOUNCE (see the CMakeLists patch comment): stock JUCE speaks
// announcements itself through SAPI whenever UiaClientsAreListening() is
// true, a machine-wide flag any UIA client process flips on. Hand the text
// to UI Automation as a notification event instead, so only an actual
// screen reader reads it (in its own voice) and nothing speaks otherwise.
static bool t3kRaiseUiaNotification (const String& text, AccessibilityHandler::AnnouncementPriority priority)
{
    auto* handler = []() -> AccessibilityHandler*
    {
        for (auto* c = Component::getCurrentlyFocusedComponent(); c != nullptr; c = c->getParentComponent())
            if (auto* h = c->getAccessibilityHandler())
                return h;

        for (int i = ComponentPeer::getNumPeers(); --i >= 0;)
            if (auto* peer = ComponentPeer::getPeer (i))
                if (auto* h = peer->getComponent().getAccessibilityHandler())
                    return h;

        return nullptr;
    }();

    if (handler == nullptr)
        return false;

    bool raised = false;

    getProviderWithCheckedWrapper (*handler, [&] (WindowsUIAWrapper*, ComSmartPtr<IRawElementProviderSimple>& provider)
    {
        // HRESULT UiaRaiseNotificationEvent (IRawElementProviderSimple*, NotificationKind,
        //                                    NotificationProcessing, BSTR displayString,
        //                                    BSTR activityId) -- Windows 10 1709+, so it is
        // resolved at runtime; older systems simply stay quiet.
        using RaiseFunc = HRESULT (WINAPI*) (IRawElementProviderSimple*, int, int, BSTR, BSTR);

        auto uiaModule = ::GetModuleHandleA ("UIAutomationCore.dll");

        if (uiaModule == nullptr)
            return;

        JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wcast-function-type")
        auto raise = (RaiseFunc) ::GetProcAddress (uiaModule, "UiaRaiseNotificationEvent");
        JUCE_END_IGNORE_WARNINGS_GCC_LIKE

        if (raise == nullptr)
            return;

        const int kind = 2; // NotificationKind_ActionCompleted
        const int processing = priority == AccessibilityHandler::AnnouncementPriority::high   ? 0  // NotificationProcessing_ImportantAll
                             : priority == AccessibilityHandler::AnnouncementPriority::medium ? 2  // NotificationProcessing_All
                                                                                               : 3; // NotificationProcessing_MostRecent

        auto* display  = ::SysAllocString (text.toWideCharPointer());
        auto* activity = ::SysAllocString (L"JUCE.Announcement");

        raised = SUCCEEDED (raise (provider, kind, processing, display, activity));

        ::SysFreeString (activity);
        ::SysFreeString (display);
    });

    return raised;
}

void AccessibilityHandler::postAnnouncement (const String& announcementString, AnnouncementPriority priority)
{
    if (! areAnyAccessibilityClientsActive())
        return;

    // T3K_UIA_ANNOUNCE: never speak in-process through SAPI (SpVoiceWrapper);
    // the UIA notification is read by the user's screen reader, if any.
    t3kRaiseUiaNotification (announcementString, priority);
}]=])
        string(REPLACE "\n" "${_juce_nl}" _juce_a11y_announce_old "${_juce_a11y_announce_old}")
        string(REPLACE "\n" "${_juce_nl}" _juce_a11y_announce_new "${_juce_a11y_announce_new}")
        string(REPLACE "${_juce_a11y_announce_old}" "${_juce_a11y_announce_new}" _juce_a11y_win_src "${_juce_a11y_win_src}")
        if (NOT _juce_a11y_win_src MATCHES "T3K_UIA_ANNOUNCE")
            message(FATAL_ERROR
                "T3K_UIA_ANNOUNCE: failed to patch ${_juce_a11y_win_cpp}. "
                "The JUCE source layout likely changed in this version. Update the patch "
                "anchors in CMakeLists.txt.")
        endif()
        file(WRITE "${_juce_a11y_win_cpp}" "${_juce_a11y_win_src}")
        message(STATUS "Patched JUCE Accessibility (Windows): announcements go to the screen reader via UIA, not in-process SAPI speech")
    endif()
endif()

# Download GoogleTest Framework using CPM
CPMAddPackage(
    NAME GOOGLETEST
    GITHUB_REPOSITORY google/googletest
    GIT_TAG v1.15.2
    VERSION 1.15.2
    SOURCE_DIR ${LIB_DIR}/googletest
    OPTIONS
        "INSTALL_GTEST OFF"
)

enable_testing() # Allow running build tests

option(T3K_PROFILE "Record audio callback stage timings to $T3K_PROFILE_OUT (plugin/include/StageProfiler.h)" OFF)
if (T3K_PROFILE)
    add_compile_definitions(T3K_PROFILE=1)
endif()

add_subdirectory(plugin) # Add plugin project
# The DSP suite is a host-run console binary (it reads test assets off the
# build machine's disk and is driven by script/test-dsp.sh). Cross-compiling it
# for iOS produces something that cannot be run, so keep it out of that build.
if (NOT T3K_IOS)
    add_subdirectory(test)   # DSP test suite (DspTests, see script/test-dsp.sh)
    add_subdirectory(tools)  # maintainer utilities (PresetTool), EXCLUDE_FROM_ALL
endif()
