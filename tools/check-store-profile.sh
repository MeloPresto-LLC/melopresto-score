#!/usr/bin/env bash
# melopresto-score: CI gate for the MELO_SCORE_STORE_BUILD ("store profile").
#
# Fails (exit 1) if:
#   - MUSE_MODULE_CLOUD, MUSE_MODULE_UPDATE, or
#     MUSE_MODULE_DIAGNOSTICS_CRASHPAD_CLIENT are not OFF in the generated
#     config headers (i.e. the cloud / update-feed / crash-upload modules are
#     actually linked in), or
#   - the built binary contains a musescore.com or audio.com URL.
#
# This intentionally does NOT fail on ordinary UI copy mentioning those
# services, or on musescore.org click-only links. The gate is about endpoint
# literals that could be used by a network-capable path; the audit script
# separately reports all source and binary strings for human review.
#
# Usage:
#   tools/check-store-profile.sh <build-dir> [binary-path]
#
# Exit status: 0 = pass, 1 = one or more checks failed (details on stdout).

set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

build_dir="${1:-}"
if [[ -z "$build_dir" ]]; then
    echo "usage: $0 <build-dir> [binary-path]" >&2
    exit 2
fi
if [[ "$build_dir" != /* ]]; then
    build_dir="$root/$build_dir"
fi
if [[ ! -d "$build_dir" ]]; then
    echo "FAIL: build dir not found: $build_dir" >&2
    exit 1
fi

source "$root/tools/lib/store-profile-checks.sh"

binary_path="${2:-}"
if [[ -z "$binary_path" ]]; then
    binary_path="$(find_app_binary "$build_dir")"
fi

failures=0

check_module_off() {
    local name="$1"
    local val
    val="$(effective_define "$name" "$framework_config_h" "$app_config_h")"
    if [[ "$val" == "ON" ]]; then
        echo "FAIL: $name is ON (expected OFF) - module is linked into the store-profile build"
        failures=$((failures + 1))
    elif [[ "$val" == "UNKNOWN" ]]; then
        echo "FAIL: $name could not be determined (no muse_framework_config.h/app_config.h found under $build_dir - did the build finish?)"
        failures=$((failures + 1))
    else
        echo "PASS: $name is OFF"
    fi
}

check_module_off "MUSE_MODULE_CLOUD"
check_module_off "MUSE_MODULE_UPDATE"
check_module_off "MUSE_MODULE_DIAGNOSTICS_CRASHPAD_CLIENT"

if [[ -z "$binary_path" || ! -f "$binary_path" ]]; then
    echo "FAIL: no built binary found under $build_dir (looked via find_app_binary; pass it explicitly as \$2 if it lives elsewhere)"
    failures=$((failures + 1))
else
    for host in 'musescore\.com' 'audio\.com'; do
        hits="$(strings -a "$binary_path" 2>/dev/null \
            | grep -Eio 'https?://[^"[:space:]<>]+' \
            | grep -Ei '^https?://([[:alnum:]-]+\.)*'"$host"'([/:]|$)' \
            | sort -u)"
        if [[ -n "$hits" ]]; then
            echo "FAIL: binary contains '$host' URL(s):"
            echo "$hits" | sed 's/^/  /'
            failures=$((failures + 1))
        else
            echo "PASS: binary contains no '$host' URL"
        fi
    done
fi

echo
if [[ "$failures" -eq 0 ]]; then
    echo "check-store-profile: PASS (0 failures)"
    exit 0
else
    echo "check-store-profile: FAIL ($failures failure(s))"
    exit 1
fi
