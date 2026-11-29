#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Set the project version everywhere it is tracked.
#
#   tools/set_version.sh <current-version> <new-version>
#
# The release workflow calls this with the current and the next minor version.
# If a new file starts carrying the version, the check at the end fails so the
# script (or the file) can be updated instead of leaving a stale version behind.
set -eu

if [ $# -ne 2 ]; then
    echo "usage: $0 <current-version> <new-version>" >&2
    exit 2
fi

old=$1
new=$2
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"

case "$old$new" in
*[!0-9.]*|"")
    echo "versions must look like 1.2.3 (got '$old' -> '$new')" >&2
    exit 2
    ;;
esac

sed -i.bak "s/PF_VERSION      \"$old\"/PF_VERSION      \"$new\"/" base/base.h
sed -i.bak "s/Version=\"$old\"/Version=\"$new\"/" docs/API.md
rm -f base/base.h.bak docs/API.md.bak

leftover=$(git grep -n "\"$old\"" -- . ':!third_party' || true)
if [ -n "$leftover" ]; then
    echo "these files still mention $old and need updating:" >&2
    printf '%s\n' "$leftover" >&2
    exit 1
fi

echo "version $old -> $new"
