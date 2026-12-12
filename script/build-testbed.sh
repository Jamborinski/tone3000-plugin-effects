#!/usr/bin/env bash
# build-testbed.sh — fast UI testbed builds for build-ui/ (standalone CMake project).
#
# Usage:
#   bash script/build-testbed.sh [target ...]
#   target defaults to: UiTestbed TileShot
#   e.g.  bash script/build-testbed.sh TileShot
#
# Uses ccache (expects a static binary at $HOME/bin/ccache). If build-ui/ was
# configured without CMAKE_CXX_COMPILER_LAUNCHER, reconfigures it in-place with
# the -D launcher flag (no CMakeLists changes). Builds with --parallel 12.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$REPO_ROOT/build-ui"
SRC_DIR="$REPO_ROOT/plugin/ui/testbed"
CCACHE="$HOME/bin/ccache"
# House OOM cap: never bare -j/-j32 on heavy C++ -- 32x cc1plus peaks ~48 GB
# and OOM-kills the whole cgroup; -j12 stays ~9-24 GB on a 60 GiB box
# (full policy: .pi/agents.md, local-only).
JOBS="${T3K_BUILD_JOBS:-12}"

# (a) ccache on PATH (so reconfigure picks it up by name as well as absolute path)
export PATH="$HOME/bin:$PATH"

if [[ ! -x "$CCACHE" ]]; then
  echo "build-testbed.sh: $CCACHE not found/not executable — falling back to plain build (no ccache)." >&2
fi

# (b) ensure build-ui is wired to ccache (idempotent; never touches other build trees)
if [[ -f "$BUILD_DIR/CMakeCache.txt" ]]; then
  if ! grep -q '^CMAKE_CXX_COMPILER_LAUNCHER:' "$BUILD_DIR/CMakeCache.txt"; then
    echo "build-testbed.sh: reconfiguring $BUILD_DIR with ccache launcher ..."
    cmake -S "$SRC_DIR" -B "$BUILD_DIR" -DCMAKE_CXX_COMPILER_LAUNCHER="$CCACHE"
  fi
else
  echo "build-testbed.sh: no CMakeCache.txt — configuring $BUILD_DIR fresh ..."
  cmake -S "$SRC_DIR" -B "$BUILD_DIR" -DCMAKE_CXX_COMPILER_LAUNCHER="$CCACHE"
fi

# (c) build
targets=("$@")
if [[ ${#targets[@]} -eq 0 ]]; then
  targets=(UiTestbed TileShot)
fi
cmake --build "$BUILD_DIR" --parallel "$JOBS" --target "${targets[@]}"
