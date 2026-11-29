#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Install PSPLINK (PSPLink v3.2.1, built for 6.60) on a real PSP over USB.
#
# On the PSP: Settings -> USB Connection -> press X, then:
#
#   tools/install_psplink.sh                    # auto-detect the card
#   tools/install_psplink.sh -m /Volumes/PSP    # blank card without PSP/GAME
#
# PSPLINK then appears under Game -> Memory Stick -> PSPLink.  Launch it and
# the USB shell (pspsh) is available on the host.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=$ROOT/build/psplink
MNT=

usage() {
    sed -n '2,14p' "$0" | sed 's/^# \{0,1\}//'
    exit 1
}

while [ $# -gt 0 ]; do
    case "$1" in
        -m|--mount) MNT=${2:-}; shift 2 ;;
        -h|--help) usage ;;
        *) echo "unknown argument: $1" >&2; usage ;;
    esac
done

for f in EBOOT.PBP psplink.prx psplink.ini usbhostfs.prx psplink_user.prx usbgdb.prx; do
    if [ ! -f "$SRC/$f" ]; then
        echo "missing $SRC/$f" >&2
        echo "build it with: make -f Makefile.psp all (psplinkusb)" >&2
        exit 1
    fi
done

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
        echo "No PSP Memory Stick found." >&2
        echo "On the PSP open Settings -> USB Connection and press X, then retry." >&2
        echo "Mounted volumes:" >&2
        ls -1 /Volumes >&2
        exit 2
    fi
fi

[ -d "$MNT" ] || { echo "mount point does not exist: $MNT" >&2; exit 2; }

DEST="$MNT/PSP/GAME/PSPLINK"
echo "Memory Stick: $MNT"
mkdir -p "$DEST" || exit 3
for f in EBOOT.PBP psplink.prx psplink.ini usbhostfs.prx psplink_user.prx usbgdb.prx; do
    if ! COPYFILE_DISABLE=1 cp "$SRC/$f" "$DEST/$f"; then
        echo "copy failed: $f" >&2
        exit 3
    fi
    if ! cmp -s "$SRC/$f" "$DEST/$f"; then
        echo "verification failed: $f" >&2
        exit 4
    fi
done
sync

echo "installed PSPLINK -> $DEST"
ls -l "$DEST"

if diskutil eject "$MNT" >/dev/null 2>&1; then
    echo "ejected $MNT"
else
    echo "could not eject $MNT; unmount it from Finder when you are done"
fi

echo
echo "Next: on the PSP open Game -> Memory Stick -> PSPLink."
echo "Then on this Mac: ~/pspdev/bin/pspsh        (add -e 'ls' for one command)"
