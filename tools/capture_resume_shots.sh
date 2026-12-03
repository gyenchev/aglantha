#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerates docs/screenshots/detail-resume/*.png from the host simulator.
#
# The walkthrough opens a partly watched movie, shows the single Resume button
# and its Resume/Start over popup, then does the same for a season whose
# next-up episode has a saved position.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
PORT=${AGLANTHA_FAKE_PORT:-18104}
DATA=build/sim-data
SHOTS=build/shots
OUT=docs/screenshots/detail-resume

mkdir -p "$SHOTS" "$OUT"
rm -rf "$DATA"
mkdir -p "$DATA"

AGLANTHA_DATA="$DATA" python3 tests/fake_jellyfin.py --port "$PORT" --mode normal \
    >"$SHOTS/fake.log" 2>&1 &
FAKE_PID=$!
trap 'kill "$FAKE_PID" 2>/dev/null || true' EXIT INT TERM

# Wait for the fake server.
i=0
while [ "$i" -lt 100 ]; do
    if curl -s "http://127.0.0.1:$PORT/System/Info/Public" >/dev/null 2>&1; then
        break
    fi
    i=$((i + 1))
    sleep 0.1
done

export JELLYFIN_HOST=127.0.0.1
export JELLYFIN_PORT="$PORT"
export JELLYFIN_USER=admin
export JELLYFIN_PASSWORD=secret

shot() {
    if command -v sips >/dev/null 2>&1; then
        sips -s format png "$SHOTS/$1.ppm" --out "$OUT/$1.png" >/dev/null
    elif command -v magick >/dev/null 2>&1; then
        magick "$SHOTS/$1.ppm" "$OUT/$1.png"
    elif command -v convert >/dev/null 2>&1; then
        convert "$SHOTS/$1.ppm" "$OUT/$1.png"
    else
        python3 tools/ppm_to_png.py "$SHOTS/$1.ppm" "$OUT/$1.png"
    fi
}

make sim >/dev/null
./build/aglantha-sim --data "$DATA" --script tests/ui_resume_walkthrough.txt \
    --shot "$SHOTS/resume-final.ppm" >/dev/null

shot 01-movie-resume
shot 02-movie-resume-popup
shot 03-movie-play
shot 04-series-play-next
shot 05-season-resume
shot 06-season-resume-popup

echo "wrote $OUT/*.png"
