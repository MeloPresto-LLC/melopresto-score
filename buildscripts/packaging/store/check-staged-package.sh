#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
root="$1"
test -d "$root"
bad="$(find "$root" \( -iname '*fdk*aac*' -o -iname '*winsparkle*' -o -iname '*appimageupdatetool*' \) -print)"
if [[ -n "$bad" ]]; then
    printf 'Unexpected library or direct updater in store payload:\n%s\n' "$bad" >&2
    exit 1
fi
