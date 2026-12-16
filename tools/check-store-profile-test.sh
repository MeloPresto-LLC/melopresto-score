#!/usr/bin/env bash
# melopresto-score: self-test for tools/check-store-profile.sh.
#
# Builds synthetic fixture "build dirs" (no cmake/ninja involved - just the
# generated-header shape check-store-profile.sh actually reads) covering one
# passing case and three failing cases, and asserts the real exit code
# matches. This is the regression test that would have caught a
# check-store-profile.sh that always exits 0, or that stops checking a host
# string, etc.
#
# Usage: tools/check-store-profile-test.sh
# Exit status: 0 if every case behaved as expected, 1 otherwise.

set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
checker="$root/tools/check-store-profile.sh"

workdir="$(mktemp -d "${TMPDIR:-/tmp}/check-store-profile-test.XXXXXX")"
trap 'rm -rf "$workdir"' EXIT

overall_failures=0

# make_fixture NAME CLOUD_ON UPDATE_ON CRASHPAD_ON BINARY_CONTENT
# CLOUD_ON/UPDATE_ON/CRASHPAD_ON: "1" to #define the module ON, "0" for #undef.
make_fixture() {
    local name="$1" cloud_on="$2" update_on="$3" crashpad_on="$4" binary_content="$5"
    local dir="$workdir/$name"
    mkdir -p "$dir/src/app"

    define_line() {
        local macro="$1" on="$2"
        if [[ "$on" == "1" ]]; then
            echo "#define $macro 1"
        else
            echo "/* #undef $macro */"
        fi
    }

    {
        define_line MUSE_MODULE_CLOUD "$cloud_on"
        define_line MUSE_MODULE_UPDATE "$update_on"
        define_line MUSE_MODULE_DIAGNOSTICS_CRASHPAD_CLIENT "$crashpad_on"
    } > "$dir/muse_framework_config.h"
    echo "#define MUE_BUILD_MUSESOUNDS_MODULE 1" > "$dir/app_config.h"

    if [[ -n "$binary_content" ]]; then
        printf '%s\n' "$binary_content" > "$dir/src/app/mscore"
        chmod +x "$dir/src/app/mscore"
    fi

    echo "$dir"
}

# assert_exit NAME EXPECTED_STATUS BUILD_DIR
assert_exit() {
    local name="$1" expected="$2" dir="$3"
    local out status
    out="$("$checker" "$dir" 2>&1)"
    status=$?
    if [[ "$status" -eq "$expected" ]]; then
        echo "PASS: $name (exit $status, expected $expected)"
    else
        echo "FAIL: $name (exit $status, expected $expected)"
        echo "--- checker output ---"
        echo "$out" | sed 's/^/    /'
        echo "----------------------"
        overall_failures=$((overall_failures + 1))
    fi
}

# 1. Everything correctly OFF, clean binary -> PASS (exit 0).
good_dir="$(make_fixture good 0 0 0 'nothing interesting here')"
assert_exit "all-modules-off-clean-binary" 0 "$good_dir"

# 2. Cloud module still linked -> FAIL (exit 1).
cloud_on_dir="$(make_fixture cloud-on 1 0 0 'nothing interesting here')"
assert_exit "cloud-module-on" 1 "$cloud_on_dir"

# 3. Update module still linked -> FAIL (exit 1).
update_on_dir="$(make_fixture update-on 0 1 0 'nothing interesting here')"
assert_exit "update-module-on" 1 "$update_on_dir"

# 4. Crashpad client still linked -> FAIL (exit 1).
crashpad_on_dir="$(make_fixture crashpad-on 0 0 1 'nothing interesting here')"
assert_exit "crashpad-client-on" 1 "$crashpad_on_dir"

# 5. Modules all off, but the binary leaked a musescore.com URL -> FAIL (exit 1).
musescore_leak_dir="$(make_fixture musescore-leak 0 0 0 'https://desktop.musescore.com/editor/v1')"
assert_exit "musescore-com-string-in-binary" 1 "$musescore_leak_dir"

# 6. Modules all off, but the binary leaked an audio.com URL -> FAIL (exit 1).
audiocom_leak_dir="$(make_fixture audiocom-leak 0 0 0 'https://api.audio.com/v1')"
assert_exit "audio-com-string-in-binary" 1 "$audiocom_leak_dir"

# 7. Modules all off, but no binary was built at all -> FAIL (exit 1), not a
#    silent pass.
no_binary_dir="$(make_fixture no-binary 0 0 0 '')"
assert_exit "missing-binary" 1 "$no_binary_dir"

# Qt embeds URLs as UTF-16 in compiled QML. Check both byte orders, including
# a string beginning on an odd byte boundary and a mixed-case subdomain.
for encoding in utf-16le utf-16be; do
    qt_dir="$(make_fixture "$encoding" 0 0 0 '')"
    python3 - "$encoding" "$qt_dir/src/app/mscore" <<'ENDPY'
import sys
from pathlib import Path
Path(sys.argv[2]).write_bytes(b"x" + "HTTPS://Desktop.MuseScore.COM/?x".encode(sys.argv[1]))
ENDPY
    assert_exit "qml-leak-$encoding" 1 "$qt_dir"
done

echo
if [[ "$overall_failures" -eq 0 ]]; then
    echo "check-store-profile-test: ALL CASES PASSED"
    exit 0
else
    echo "check-store-profile-test: $overall_failures CASE(S) MISBEHAVED"
    exit 1
fi
