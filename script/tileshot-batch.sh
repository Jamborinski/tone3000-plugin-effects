#!/usr/bin/env bash
# tileshot-batch.sh — parallel batch renderer for the UiTestbed TileShot tool.
#
# Usage:
#   bash script/tileshot-batch.sh [--out DIR] [--scale N] [--jobs N] [--kinds a b c]
#
#   --out DIR     output directory (default: /tmp/tileshots)
#   --scale N     render scale factor (default: 2)
#   --jobs N      parallel render count (default: 8)
#   --kinds ...   tile names to render (default: all names from `TileShot --list`)
#
# Starts ONE Xvfb on a free high display number (kills it on exit), renders each
# kind with `TileShot --tile <kind> --scale N --out <dir>/<kind>.png` under that
# DISPLAY with --jobs-way parallelism (wait -n pacing). Safe to re-run: outputs
# are overwritten. Prints a summary: N ok / M failed (+ failing names).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TILESHOT="$REPO_ROOT/build-ui/TileShot_artefacts/Release/TileShot"

OUT="/tmp/tileshots"
SCALE=2
JOBS=8
KINDS=()

while [[ $# -gt 0 ]]; do
  case "$1" in
    --out)    OUT="$2"; shift 2 ;;
    --scale)  SCALE="$2"; shift 2 ;;
    --jobs)   JOBS="$2"; shift 2 ;;
    --kinds)  shift; while [[ $# -gt 0 && "$1" != --* ]]; do KINDS+=("$1"); shift; done ;;
    *) echo "tileshot-batch.sh: unknown argument: $1" >&2; exit 2 ;;
  esac
done

if [[ ! -x "$TILESHOT" ]]; then
  echo "tileshot-batch.sh: TileShot binary not found at $TILESHOT — build it first:" >&2
  echo "  bash script/build-testbed.sh TileShot" >&2
  exit 1
fi
mkdir -p "$OUT"

# Default kinds: everything TileShot can render.
if [[ ${#KINDS[@]} -eq 0 ]]; then
  mapfile -t KINDS < <(DISPLAY=:0 "$TILESHOT" --list 2>/dev/null | awk 'NR>1 && $1 {print $1}')
  if [[ ${#KINDS[@]} -eq 0 ]]; then
    echo "tileshot-batch.sh: failed to get tile list from $TILESHOT --list" >&2
    exit 1
  fi
fi

# --- One shared Xvfb on a free high display number -------------------------
DISPLAY_NUM=""
for d in 97 98 99 100 101; do
  if [[ ! -e "/tmp/.X${d}-lock" && ! -e "/tmp/.X11-unix/X${d}" ]]; then
    DISPLAY_NUM=$d
    break
  fi
done
if [[ -z "$DISPLAY_NUM" ]]; then
  echo "tileshot-batch.sh: no free display in :97-:101" >&2
  exit 1
fi
XVFB_PID=""
cleanup() {
  if [[ -n "$XVFB_PID" ]] && kill -0 "$XVFB_PID" 2>/dev/null; then
    kill "$XVFB_PID" 2>/dev/null || true
  fi
}
trap cleanup EXIT

Xvfb ":$DISPLAY_NUM" -screen 0 1280x1024x24 -nolisten tcp >/dev/null 2>&1 &
XVFB_PID=$!
# Keep Xvfb out of the job table so render pacing counts only render jobs.
disown "$XVFB_PID"
# Wait for the X socket to come up.
for _ in $(seq 1 50); do
  [[ -e "/tmp/.X11-unix/X$DISPLAY_NUM" ]] && break
  sleep 0.1
done
if [[ ! -e "/tmp/.X11-unix/X$DISPLAY_NUM" ]]; then
  echo "tileshot-batch.sh: Xvfb :$DISPLAY_NUM did not start" >&2
  exit 1
fi
export DISPLAY=":$DISPLAY_NUM"

# --- Parallel render with wait -n pacing ------------------------------------
declare -A PID_KIND=()
OK=0
FAILED=()
PENDING=${#KINDS[@]}

render_one() {
  local kind="$1"
  "$TILESHOT" --tile "$kind" --scale "$SCALE" --out "$OUT/$kind.png" >/dev/null 2>&1
}

for kind in "${KINDS[@]}"; do
  # Pacing: keep at most $JOBS renders in flight.
  while [[ $(jobs -rp | wc -l) -ge $JOBS ]]; do
    wait -n || true
  done
  render_one "$kind" &
  PID_KIND[$!]=$kind
done
wait

for pid in "${!PID_KIND[@]}"; do
  kind="${PID_KIND[$pid]}"
  if [[ -s "$OUT/$kind.png" ]]; then
    OK=$((OK+1))
  else
    FAILED+=("$kind")
  fi
done

echo "tileshot-batch: $OK ok / ${#FAILED[@]} failed ($PENDING total) -> $OUT (scale $SCALE, jobs $JOBS, display :$DISPLAY_NUM)"
if [[ ${#FAILED[@]} -gt 0 ]]; then
  echo "failed: ${FAILED[*]}"
  exit 1
fi
