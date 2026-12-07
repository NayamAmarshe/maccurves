#!/usr/bin/env bash
# Replays one recorded touchpad session through two libinput builds and saves what each one outputs.
# Run as root (it creates a virtual touchpad):
#   sudo bash ab-replay.sh RECORDING.yml OUTDIR PYTHON REPLAY.py LIBINPUT-DEBUG-EVENTS_BINARY STOCK_LIB PATCHED_LIB
# Your real cursor will move while it runs. Do not touch the touchpad.
set -euo pipefail
REC=$1; OUT=$2; PY=$3; REPLAY=$4; TOOL=$5; STOCK=$6; PATCHED=$7
mkdir -p "$OUT"
for v in stock patched; do
  lib=$STOCK; [ $v = patched ] && lib=$PATCHED
  mkdir -p "$OUT/lib-$v"; ln -sf "$lib" "$OUT/lib-$v/libinput.so.10"
  echo "== $v: $lib  (marker strings: $(strings "$lib" | grep -c LIBINPUT_TOUCHPAD_ACCEL))"
  "$PY" "$REPLAY" "$REC" --replay-after 4 --once > "$OUT/replay-$v.log" 2>&1 &
  RP=$!
  for _ in $(seq 50); do node=$(grep -o '^/dev/input/event[0-9]*' "$OUT/replay-$v.log" 2>/dev/null | head -1 || true); [ -n "$node" ] && break; sleep 0.2; done
  [ -n "$node" ] || { echo "replay device did not appear"; cat "$OUT/replay-$v.log"; exit 1; }
  LD_LIBRARY_PATH="$OUT/lib-$v" "$TOOL" --device "$node" > "$OUT/events-$v.txt" 2>&1 &
  DP=$!
  wait $RP; sleep 1; kill $DP 2>/dev/null || true; wait $DP 2>/dev/null || true
  echo "   $(grep -c POINTER_MOTION "$OUT/events-$v.txt") motion events recorded"
  unset node
done
chown -R "${SUDO_USER:-root}" "$OUT"
echo "done"
