#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Install Aglantha on a real PSP over USB.
#
# On the PSP: Settings -> USB Connection -> press X.  The Memory Stick mounts
# under /Volumes on macOS.  Then run:
#
#   tools/deploy_psp.sh                       # auto-detect the card
#   tools/deploy_psp.sh -m /Volumes/PSP       # when the card has no PSP/ yet
#   tools/deploy_psp.sh -e /path/to/EBOOT.PBP
#
# The script never creates script.txt or any other file the app would read as
# input, and it unmounts the card afterwards.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=$ROOT/psp/EBOOT.PBP
MNT=

usage() {
    sed -n '2,14p' "$0" | sed 's/^# \{0,1\}//'
    exit 1
}

while [ $# -gt 0 ]; do
    case "$1" in
        -m|--mount) MNT=${2:-}; shift 2 ;;
        -e|--eboot) SRC=${2:-}; shift 2 ;;
        -h|--help) usage ;;
        *) echo "unknown argument: $1" >&2; usage ;;
    esac
done

if [ ! -f "$SRC" ]; then
    echo "no EBOOT at $SRC (run 'make -C psp' first, or pass -e)" >&2
    exit 1
fi

find_mount() {
    for m in /Volumes/*; do
        [ -d "$m" ] || continue
        case "$(basename "$m")" in
            "Macintosh HD"|"com.apple.TimeMachine"*) continue ;;
        esac
        if [ -d "$m/PSP/GAME" ] || [ -d "$m/PSP/SAVEDATA" ]; then
            echo "$m"
            return 0
        fi
    done
    return 1
}

if [ -z "$MNT" ]; then
    if ! MNT=$(find_mount); then
        echo "No PSP Memory Stick found (a card with PSP/ on it)." >&2
        echo "On the PSP open Settings -> USB Connection and press X, then retry." >&2
        echo "For a blank card, pass its mount point: tools/deploy_psp.sh -m /Volumes/<name>" >&2
        echo "Mounted volumes:" >&2
        ls -1 /Volumes >&2
        exit 2
    fi
fi

if [ ! -d "$MNT" ]; then
    echo "mount point does not exist: $MNT" >&2
    exit 2
fi

DEST="$MNT/PSP/GAME/AGLANTHA"
echo "Memory Stick: $MNT"
mkdir -p "$DEST" || exit 3

# Avoid macOS AppleDouble side files on the FAT card.
if ! COPYFILE_DISABLE=1 cp "$SRC" "$DEST/EBOOT.PBP"; then
    echo "copy failed (is the card write-protected or failing?)" >&2
    exit 3
fi
sync

if cmp -s "$SRC" "$DEST/EBOOT.PBP"; then
    echo "installed $(basename "$SRC") -> $DEST/EBOOT.PBP"
    ls -l "$DEST/EBOOT.PBP"
else
    echo "verification failed: $DEST/EBOOT.PBP differs" >&2
    exit 4
fi

# The TTF renderer needs the fonts folder; keep user-added faces intact.
FONT_SRC="$ROOT/third_party/fonts"
if [ -d "$FONT_SRC" ]; then
    mkdir -p "$DEST/fonts"
    for f in DejaVuSans.ttf NotoSans-Regular.ttf Roboto-Regular.ttf \
             OpenSans-Regular.ttf DejaVu-LICENSE.txt NotoSans-LICENSE.txt \
             Roboto-LICENSE.txt OpenSans-LICENSE.txt; do
        [ -f "$FONT_SRC/$f" ] || continue
        if ! COPYFILE_DISABLE=1 cp "$FONT_SRC/$f" "$DEST/fonts/$f"; then
            echo "font copy failed: $f" >&2
            exit 3
        fi
    done
    echo "installed fonts -> $DEST/fonts"
fi

if [ -f "$DEST/settings.txt.secrets" ]; then
    echo "note: settings.txt.secrets was sealed on another console and will be ignored"
fi

if diskutil eject "$MNT" >/dev/null 2>&1; then
    echo "ejected $MNT - unplug the cable and start Aglantha from the Game menu"
else
    echo "could not eject $MNT; unmount it from Finder when you are done"
fi
