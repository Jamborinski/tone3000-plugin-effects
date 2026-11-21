# Windows x86_64 MinGW cross-compile toolchain (CMake 3.27+ / 4.x).
#
# CMake 4.x ignores -DCMAKE_SYSTEM_NAME from the command line (it must come
# from a toolchain file), so a plain `cmake -DCMAKE_SYSTEM_NAME=Windows ..` no
# longer triggers cross-compilation. Use this file instead:
#
#   cmake -DCMAKE_TOOLCHAIN_FILE=cmake/windows-mingw-toolchain.cmake -B build-win -G "Unix Makefiles" ..
#
# Requires the mingw-w64-x86-64 toolchain (x86_64-w64-mingw32-g++-posix).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(CMAKE_C_COMPILER   x86_64-w64-mingw32-gcc-posix)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++-posix)
set(CMAKE_RC_COMPILER  x86_64-w64-mingw32-windres)

# MinGW sysroot: find Windows libs/headers in the cross tree, host tools on PATH.
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
