# Windows x86_64 MinGW-w64 cross-compile toolchain file.
#
# Usage:
#   cmake -B build-win -S . \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake \
#     -DCMAKE_BUILD_TYPE=Release \
#     -DBUILD_AAX=OFF -DBUILD_LV2=OFF -DBUILD_CLAP=OFF -DBUILD_VST3=OFF
#
# Uses the -posix MinGW-w64 compilers (proven to build JUCE on this system).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(TOOLCHAIN_PREFIX x86_64-w64-mingw32)
set(CMAKE_C_COMPILER   ${TOOLCHAIN_PREFIX}-gcc-posix)
set(CMAKE_CXX_COMPILER ${TOOLCHAIN_PREFIX}-g++-posix)
set(CMAKE_RC_COMPILER  ${TOOLCHAIN_PREFIX}-windres)

# MinGW sysroot: Windows libs/headers in the cross tree, host tools on PATH.
set(CMAKE_FIND_ROOT_PATH /usr/${TOOLCHAIN_PREFIX})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Keep the Windows headers lean; avoids conflicts pulling in unused win32 bits.
set(CMAKE_C_FLAGS_INIT   "-DWIN32_LEAN_AND_MEAN")
set(CMAKE_CXX_FLAGS_INIT "-DWIN32_LEAN_AND_MEAN")
