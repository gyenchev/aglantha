#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerates docs/screenshots/self-update/*.png from the host simulator.
#
# The fake server serves a GitHub releases fixture and a small valid PBP.  The
# 4 ms per-chunk delay makes the progress state last long enough to capture;
# the host has no CFW loader, so the last frame is the manual fallback.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
PORT=${AGLANTHA_FAKE_PORT:-18120}
DATA=build/sim-update
SHOTS=build/shots
OUT=docs/screenshots/self-update

mkdir -p "$SHOTS" "$OUT"
rm -rf "$DATA"
mkdir -p "$DATA"

AGLANTHA_DATA="$DATA" python3 tests/fake_jellyfin.py --port "$PORT" \
    --mode normal --update-delay-ms 4 >"$SHOTS/fake-update.log" 2>&1 &
FAKE_PID=$!
trap 'kill "$FAKE_PID" 2>/dev/null || true' EXIT INT TERM

i=0
while [ "$i" -lt 100 ]; do
    if curl -s "http://127.0.0.1:$PORT/System/Info/Public" >/dev/null 2>&1; then
        break
    fi
    i=$((i + 1))
    sleep 0.1
done

make sim >/dev/null

JELLYFIN_HOST=127.0.0.1 JELLYFIN_PORT="$PORT" JELLYFIN_USER=admin \
JELLYFIN_PASSWORD=secret \
AGLANTHA_UPDATE_API="http://127.0.0.1:$PORT/api/github/releases" \
    ./build/aglantha-sim --data "$DATA" \
    --script tests/ui_update_walkthrough.txt \
    --shot "$SHOTS/update-final.ppm" >/dev/null

shot() { sips -s format png "$SHOTS/$1.ppm" --out "$OUT/$1.png" >/dev/null; }
shot update-settings
shot update-latest
shot update-notes-full
shot update-list
shot update-confirm
shot update-progress
# The third timed frame lands on "Update ready - installing..." with the
# 4 ms/chunk fixture; keep only that one in the docs.
shot update-ready-c
mv "$OUT/update-ready-c.png" "$OUT/update-ready.png"
shot update-fallback
