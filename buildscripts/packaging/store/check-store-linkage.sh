#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
build="$1"
grep -Fx 'MELO_SCORE_STORE_BUILD:BOOL=ON' "$build/CMakeCache.txt"
grep -Fx 'MUSE_MODULE_AUDIO_EXPORT:BOOL=OFF' "$build/CMakeCache.txt"
# Check the planned compilation/link, not just filenames after stripping.
ninja -C "$build" -t commands MuseScoreStudio > "$build/store-link-commands.txt"
test -s "$build/store-link-commands.txt"
if grep -Ei 'fdk[-_]?aac|winsparkle|appimageupdatetool' "$build/store-link-commands.txt"; then
    echo "Unexpected encoder or direct updater in Score store build graph" >&2
    exit 1
fi
