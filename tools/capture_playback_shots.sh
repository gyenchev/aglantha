#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerates docs/screenshots/playback/*.png from the host simulator.
#
# The player's running state does not exist on the host (no Media Engine), so
# the overlays are captured with the simulator's --mock-player mode, which
# fills the same fields a real stream would.  The detail prompt and the
# Settings row are captured against the fake Jellyfin server.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
PORT=${AGLANTHA_FAKE_PORT:-18102}
DATA=build/sim-data
SHOTS=build/shots
OUT=docs/screenshots/playback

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

run() { ./build/aglantha-sim --data "$DATA" "$@"; }
shot() { sips -s format png "$SHOTS/$1.ppm" --out "$OUT/$1.png" >/dev/null; }

make sim >/dev/null

cat >"$SHOTS/settings.txt" <<'EOF'
wait 220
tap select
wait 20
tap r
tap r
tap r
wait 20
tap down
tap down
tap down
wait 20
shot build/shots/01-settings-autoplay.ppm
quit
EOF
run --script "$SHOTS/settings.txt" >/dev/null
shot 01-settings-autoplay

cat >"$SHOTS/resume.txt" <<'EOF'
wait 220
tap down
wait 10
tap cross
wait 160
tap cross
wait 20
shot build/shots/02-resume-prompt.ppm
quit
EOF
run --script "$SHOTS/resume.txt" >/dev/null
shot 02-resume-prompt

cat >"$SHOTS/video.txt" <<'EOF'
wait 30
tap triangle
wait 4
tap right
tap right
tap right
tap right
wait 4
tap cross
wait 6
shot build/shots/03-player-video-panel.ppm
tap down
tap down
tap down
wait 6
shot build/shots/04-player-chapters-menu.ppm
tap cross
wait 6
tap down
tap down
wait 6
shot build/shots/05-player-chapters.ppm
quit
EOF
run --mock-player osd --script "$SHOTS/video.txt" >/dev/null
shot 03-player-video-panel
shot 04-player-chapters-menu
shot 05-player-chapters

cat >"$SHOTS/info.txt" <<'EOF'
wait 30
tap triangle
wait 4
tap right
tap right
tap right
tap right
wait 4
tap cross
wait 6
tap down
tap down
tap down
tap down
tap down
tap down
tap down
wait 6
tap cross
wait 6
shot build/shots/06-player-info.ppm
quit
EOF
run --mock-player osd --script "$SHOTS/info.txt" >/dev/null
shot 06-player-info

printf 'wait 40\nshot build/shots/07-player-skip-intro.ppm\nquit\n' >"$SHOTS/skip.txt"
run --mock-player skip --script "$SHOTS/skip.txt" >/dev/null
shot 07-player-skip-intro

printf 'wait 40\nshot build/shots/08-player-autoplay.ppm\nquit\n' >"$SHOTS/autoplay.txt"
run --mock-player autoplay --script "$SHOTS/autoplay.txt" >/dev/null
shot 08-player-autoplay

printf 'wait 40\nshot build/shots/09-player-seek-preview.ppm\nquit\n' >"$SHOTS/seek.txt"
run --mock-player seek --script "$SHOTS/seek.txt" >/dev/null
shot 09-player-seek-preview

echo "wrote $OUT/*.png"
