#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Build and package the direct-download MeloPresto Score macOS release
# candidate: build, codesign nested code with hardened runtime, DMG, sign
# the DMG, notarize, staple, validate, and sign the Sparkle appcast. This
# script never creates, stores, prints, or uploads signing secrets, and it
# never calls `op`: every secret (the Sparkle private key, the notarization
# API key) is read only from environment variables, which the caller (e.g.
# `op run --env-file=...`) is responsible for populating. A Developer ID
# identity is auto-detected from the keychain, or optional via
# --signing-identity; without one the app and DMG are explicitly marked
# ADHOC-UNSIGNED and the pipeline stops cleanly before notarization.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${MACOS_RELEASE_BUILD_DIR:-$ROOT/build-macos-release}"
OUTPUT_DIR="${MACOS_RELEASE_OUTPUT_DIR:-$BUILD_DIR/out}"
MELO_ROOT="${MELO_ROOT:-$ROOT/melo-kernel}"
SIGNING_IDENTITY="${MACOS_SIGNING_IDENTITY:-}"
RELEASE_NOTES_URL="${MACOS_RELEASE_NOTES_URL:-}"
SPARKLE_SIGN_UPDATE="${MELO_SPARKLE_SIGN_UPDATE:-$(command -v sign_update || true)}"
SPARKLE_KEYCHAIN_ACCOUNT="${MELO_SPARKLE_KEYCHAIN_ACCOUNT:-melopresto-score}"
NOTARY_KEY_ID="${MACOS_NOTARY_KEY_ID:-}"
NOTARY_ISSUER_ID="${MACOS_NOTARY_ISSUER_ID:-}"
# Build tools, signing helpers and the app itself do not need these secrets.
export -n MACOS_NOTARY_KEY_ID MACOS_NOTARY_ISSUER_ID MACOS_NOTARY_API_KEY_P8 MELO_SPARKLE_PRIVATE_KEY
UNSIGNED_REQUESTED=0
NOTARIZATION_STATUS="NOT-ATTEMPTED"
STAPLE_STATUS="NOT-ATTEMPTED"
CODESIGN_DEEP_STRICT="no"
SPCTL_NOTARIZED_DEVELOPER_ID="no"
HARDENED_RUNTIME_VERIFIED="no"
GET_TASK_ALLOW_ABSENT="no"
SPARKLE_PUBLIC_KEY_PRESENT="no"
APPCAST_VERIFIED="no"
CLOUD_OFF_VERIFIED="no"

usage() {
    cat <<'EOF'
Usage: tools/release/macos-release.sh [options]

Builds a Release arm64 app, deploys Qt, signs nested code and the DMG,
notarizes and staples when a Developer ID identity is present, generates a
signed appcast.xml, and writes SHA-256 hashes.

Options:
  --build-dir DIR          CMake build directory
  --output-dir DIR         Artifact directory
  --melo-root DIR          Kernel checkout (default: MELO_ROOT or ./melo-kernel)
  --signing-identity ID    Developer ID Application identity; default is to
                           auto-detect one from the keychain via
                           `security find-identity -v -p codesigning`. Absent
                           (none found and none given) means ad hoc signing
                           and the pipeline stops cleanly before notarization.
  --release-notes-url URL  HTTPS melopresto.com release-notes URL
  --unsigned               Do not try an EdDSA key; create a marked RC appcast
  -h, --help               Show this help

The Sparkle private key is read, in order, from MELO_SPARKLE_PRIVATE_KEY or
the Sparkle keychain account named by MELO_SPARKLE_KEYCHAIN_ACCOUNT. It is
never written to a file by this script.

Notarization credentials are read only from environment variables:
MACOS_NOTARY_KEY_ID, MACOS_NOTARY_ISSUER_ID, and the .p8 private key either
inline as MACOS_NOTARY_API_KEY_P8 or as a path in MACOS_NOTARY_API_KEY_PATH.
This script never calls `op`; populate those variables (for example with
`op run --env-file=...`) before invoking it. An inline key is written to a
mode-600 file under a private mktemp directory that is deleted by a trap as
soon as notarization finishes; no secret is ever echoed, logged, or
committed.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            BUILD_DIR="$2"
            shift 2
            ;;
        --output-dir)
            OUTPUT_DIR="$2"
            shift 2
            ;;
        --melo-root)
            MELO_ROOT="$2"
            shift 2
            ;;
        --signing-identity)
            SIGNING_IDENTITY="$2"
            shift 2
            ;;
        --release-notes-url)
            RELEASE_NOTES_URL="$2"
            shift 2
            ;;
        --unsigned)
            UNSIGNED_REQUESTED=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

# A release must never update or replace the selected checkout.
python3 "$ROOT/tools/kernel/sync-kernel.py" verify --root "$MELO_ROOT"
if [[ ! -d "$MELO_ROOT/Libraries/melo" ]]; then
    echo "Missing Kernel workspace at $MELO_ROOT/Libraries/melo" >&2
    exit 2
fi

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "macOS is required" >&2
    exit 2
fi

if [[ -n "${QT_ROOT_DIR:-}" && -d "$QT_ROOT_DIR/bin" ]]; then
    PATH="$QT_ROOT_DIR/bin:$PATH"
    export PATH
fi

for command_name in cmake ninja macdeployqt qtpaths sandbox-exec lsof codesign ditto hdiutil python3 shasum file security xcrun spctl; do
    if ! command -v "$command_name" >/dev/null 2>&1; then
        echo "required command not found: $command_name" >&2
        exit 2
    fi
done

detect_developer_id_identity() {
    (security find-identity -v -p codesigning 2>/dev/null || true) \
        | sed -nE 's/^[[:space:]]*[0-9]+\) [0-9A-Fa-f]+ "(Developer ID Application:[^"]*)".*/\1/p' \
        | awk 'NR == 1 { print }'
}

if [[ -z "$SIGNING_IDENTITY" ]]; then
    SIGNING_IDENTITY="$(detect_developer_id_identity)"
    if [[ -n "$SIGNING_IDENTITY" ]]; then
        echo "Auto-detected Developer ID identity from the keychain"
    fi
fi

if [[ ! -x "$SPARKLE_SIGN_UPDATE" ]]; then
    echo "warning: Sparkle sign_update not executable; appcast will be marked unsigned" >&2
fi

VERSION="$(sed -n '1p' "$ROOT/MELOPRESTO_VERSION")"
if [[ ! "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "invalid Score version: $VERSION" >&2
    exit 2
fi
if [[ -z "$RELEASE_NOTES_URL" ]]; then
    RELEASE_NOTES_URL="https://melopresto.com/updates/score/${VERSION}.html"
fi

PUBLIC_KEY="R0q9t9EOGfYK6it82yA2ugIX0JgIqLGc1rI5Q5VJytI="
PUBLIC_KEY_FILE="$ROOT/keys/melopresto-sparkle-ed25519.public"
if [[ "$(tr -d '[:space:]' < "$PUBLIC_KEY_FILE")" != "$PUBLIC_KEY" ]]; then
    echo "committed Sparkle public key does not match the release identity" >&2
    exit 1
fi

STAGE_DIR="$OUTPUT_DIR/stage"
APP_PATH="$OUTPUT_DIR/MeloPresto Score.app"
APP_EXECUTABLE="$APP_PATH/Contents/MacOS/mscore"
PREVIEW_PATH="$APP_PATH/Contents/PlugIns/MuseScoreQuickLookPreviewExtension.appex"
UNCOMPRESSED_DMG="$OUTPUT_DIR/.MeloPresto-Score-${VERSION}-uncompressed.dmg"
SIGNING_STATUS=""

mkdir -p "$OUTPUT_DIR"
if [[ -e "$STAGE_DIR" || -e "$APP_PATH" || -e "$UNCOMPRESSED_DMG" ]]; then
    echo "Use a fresh output directory" >&2
    exit 1
fi
mkdir -p "$STAGE_DIR"

echo "Configuring MeloPresto Score $VERSION (Release, arm64, cloud off, Sparkle on)"
cmake_extra_args=()
cmake_prefix_path="${CMAKE_PREFIX_PATH:-${QT_ROOT_DIR:-}}"
if [[ -n "$cmake_prefix_path" ]]; then
    cmake_extra_args+=("-DCMAKE_PREFIX_PATH=${cmake_prefix_path//:/;}")
fi
cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$STAGE_DIR" \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DMUSESCORE_BUILD_CONFIGURATION=app \
    -DMUSE_APP_BUILD_MODE=release \
    -DMELO_PUBLIC_ALPHA=ON \
    -DMELO_SCORE_STORE_PROFILE=OFF \
    -DMELO_SCORE_STORE_BUILD=OFF \
    -DMELO_DIRECT_DOWNLOAD_UPDATER=ON \
    -DMUSE_MODULE_CLOUD=OFF \
    -DMUSE_MODULE_CLOUD_MUSESCORECOM=OFF \
    -DMUSE_MODULE_MUSESAMPLER=OFF \
    -DMELO_ROOT="$MELO_ROOT" \
    "${cmake_extra_args[@]+"${cmake_extra_args[@]}"}"

echo "Building with at most three parallel jobs"
cmake --build "$BUILD_DIR" \
    --target MuseScoreStudio MuseScoreQuickLookPreviewExtension translations \
    --parallel 3
cmake --install "$BUILD_DIR"

if [[ ! -d "$STAGE_DIR/mscore.app" ]]; then
    echo "CMake install did not produce $STAGE_DIR/mscore.app" >&2
    exit 1
fi

echo "Deploying Qt into the app bundle"
qt_libs="$(sed -n 's/^QT_INSTALL_LIBS:PATH=//p' "$BUILD_DIR/CMakeCache.txt")"
[[ -d "$qt_libs" ]] || { echo "Cannot locate Qt libraries" >&2; exit 1; }
# Qt 6.10's macdeployqt does not know -no-codesign (added later); without the
# flag it ad-hoc signs by default. The inside-out signing below replaces
# either signature, so pass the flag only when this macdeployqt supports it.
macdeployqt_sign_args=()
if macdeployqt -help 2>&1 | grep -q -- '-no-codesign'; then
    macdeployqt_sign_args=(-no-codesign)
fi
macdeployqt "$STAGE_DIR/mscore.app" \
    -always-overwrite \
    ${macdeployqt_sign_args[@]+"${macdeployqt_sign_args[@]}"} \
    -libpath="$qt_libs" \
    -verbose=1 \
    -qmldir="$ROOT/src" \
    -qmlimport="$(qtpaths --query QT_INSTALL_QML)" \
    -executable="$STAGE_DIR/mscore.app/Contents/PlugIns/MuseScoreQuickLookPreviewExtension.appex/Contents/MacOS/MuseScoreQuickLookPreviewExtension"

# Keep the Qt QML namespace isolated from VST3 plugins, matching the existing
# local macOS packaging path.
if [[ -d "$STAGE_DIR/mscore.app/Contents/Resources/qml" ]]; then
    mv "$STAGE_DIR/mscore.app/Contents/Resources/qml" "$STAGE_DIR/mscore.app/Contents/Resources/qml_mu"
    sed -i '' 's:Resources/qml:Resources/qml_mu:g' "$STAGE_DIR/mscore.app/Contents/Resources/qt.conf"
fi
find "$STAGE_DIR/mscore.app/Contents" -type d -name '*.dSYM' -prune -exec rm -rf {} +
ditto "$STAGE_DIR/mscore.app" "$APP_PATH"

normalize_sparkle_framework() {
    local framework="$1"
    local entry
    [[ -d "$framework/Versions/B" ]] || return 0

    # The CMake install step can materialize Sparkle's framework symlinks as
    # duplicate files/directories. Restore the canonical framework layout so
    # codesign sees one concrete version rather than an ambiguous bundle.
    rm -rf "$framework/Versions/Current"
    ln -s B "$framework/Versions/Current"
    for entry in Autoupdate Headers Modules PrivateHeaders Resources Sparkle Updater.app XPCServices; do
        rm -rf "${framework:?}/$entry"
        ln -s "Versions/Current/$entry" "$framework/$entry"
    done
}

normalize_sparkle_framework "$APP_PATH/Contents/Frameworks/Sparkle.framework"

python3 - "$APP_PATH" <<'PY'
from pathlib import Path
import sys

app = Path(sys.argv[1]).resolve()
for entry in app.rglob("*"):
    if entry.is_symlink() and (not entry.exists() or app not in entry.resolve().parents):
        raise SystemExit(f"Broken or external bundle symlink: {entry}")
PY

# An incremental build may have created the extension with a private umask.
find "$PREVIEW_PATH" -type d -exec chmod a+rx {} +

sign_code() {
    local path="$1"
    local entitlements="${2:-}"
    if [[ -n "$SIGNING_IDENTITY" ]]; then
        if [[ -n "$entitlements" ]]; then
            codesign --force --options runtime --timestamp --sign "$SIGNING_IDENTITY" --entitlements "$entitlements" "$path"
        else
            codesign --force --options runtime --timestamp --sign "$SIGNING_IDENTITY" "$path"
        fi
    else
        if [[ -n "$entitlements" ]]; then
            codesign --force --sign - --timestamp=none --entitlements "$entitlements" "$path"
        else
            codesign --force --sign - --timestamp=none "$path"
        fi
    fi
}

is_macho() {
    file -b "$1" 2>/dev/null | grep -q 'Mach-O'
}

# True for the main executable of an app, appex or XPC bundle
# (Contents/MacOS/<name>). On macOS 26, codesign treats such a path as the
# enclosing bundle and validates every nested code item, so signing it before
# the nested frameworks and plugins have been re-signed fails with
# "code object is not signed at all" when those items still carry only the
# linker's ad-hoc signature (for example Qt frameworks and plugins deployed by
# macdeployqt). Bundle executables are signed when their bundle is signed.
is_bundle_main_executable() {
    local dir
    dir="$(dirname "$1")"
    [[ "$(basename "$dir")" == "MacOS" && "$(basename "$(dirname "$dir")")" == "Contents" ]]
}

# Limit the credential lifetime to the submission. Keep it out of filenames
# and discard unfiltered diagnostics, which may contain credential values.
submit_notary() (
    local dmg_path="$1" secure_dir keyfile response
    if [[ -z "$NOTARY_KEY_ID" || -z "$NOTARY_ISSUER_ID" ]]; then
        echo "Missing notarization credentials" >&2
        return 1
    fi
    umask 077
    secure_dir="$(mktemp -d "${TMPDIR:-/private/tmp}/macos-notary.XXXXXX")" || return 1
    keyfile="$secure_dir/key.p8"
    trap 'rm -f "$keyfile"; rmdir "$secure_dir"' EXIT
    if [[ -n "${MACOS_NOTARY_API_KEY_P8:-}" ]]; then
        printf '%s\n' "$MACOS_NOTARY_API_KEY_P8" > "$keyfile" || return 1
    elif [[ -f "${MACOS_NOTARY_API_KEY_PATH:-}" ]]; then
        cat "$MACOS_NOTARY_API_KEY_PATH" > "$keyfile" || return 1
    fi
    [[ -s "$keyfile" ]] || return 1

    local rc=0
    response="$(xcrun notarytool submit "$dmg_path" --key "$keyfile" \
        --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER_ID" --wait --output-format json 2>/dev/null)" || rc=$?
    printf '%s' "$response" | python3 -c '
import json, sys, uuid
try:
    result = json.load(sys.stdin)
    submission = uuid.UUID(result["id"])
    status = result["status"]
    if status not in ("Accepted", "Invalid", "Rejected", "In Progress"):
        raise ValueError()
except (TypeError, ValueError, AttributeError, KeyError):
    sys.exit("No valid notarytool submission result")
print(f"notarytool submission {submission} status {status}")
sys.exit(0 if status == "Accepted" else 1)
' || return 1
    return "$rc"
)

notarize_and_staple() {
    local app_path="$1" dmg_path="$2" app_spctl dmg_spctl
    echo "Submitting $(basename "$dmg_path") for notarization"
    submit_notary "$dmg_path" || return 1

    # This function runs in an if condition, which disables Bash errexit.
    echo "Stapling notarization ticket to app and DMG"
    xcrun stapler staple "$app_path" || return 1
    xcrun stapler staple "$dmg_path" || return 1
    xcrun stapler validate "$app_path" || return 1
    xcrun stapler validate "$dmg_path" || return 1

    codesign -vvv --deep --strict "$app_path" || return 1
    codesign -vvv --deep --strict "$dmg_path" || return 1

    app_spctl="$(spctl --assess --type execute -vv "$app_path" 2>&1)" || {
        printf '%s\n' "$app_spctl" >&2
        return 1
    }
    printf '%s\n' "$app_spctl"
    grep -Fq 'Notarized Developer ID' <<<"$app_spctl" || {
        echo "spctl assessment for app did not report Notarized Developer ID" >&2
        return 1
    }

    dmg_spctl="$(spctl --assess --type open --context context:primary-signature -vv "$dmg_path" 2>&1)" || {
        printf '%s\n' "$dmg_spctl" >&2
        return 1
    }
    printf '%s\n' "$dmg_spctl"
    grep -Fq 'Notarized Developer ID' <<<"$dmg_spctl" || {
        echo "spctl assessment for DMG did not report Notarized Developer ID" >&2
        return 1
    }
}

verify_no_get_task_allow() {
    local target entitlements_xml
    local targets=("$APP_PATH" "$APP_EXECUTABLE")
    while IFS= read -r -d '' nested; do
        targets+=("$nested")
    done < <(find "$APP_PATH/Contents" -type d \( -name '*.app' -o -name '*.xpc' -o -name '*.appex' \) -print0)

    for target in "${targets[@]}"; do
        [[ -e "$target" ]] || continue
        entitlements_xml="$(codesign -d --entitlements - --xml "$target" 2>/dev/null || true)"
        if grep -Fq 'com.apple.security.get-task-allow' <<<"$entitlements_xml"; then
            echo "error: forbidden com.apple.security.get-task-allow entitlement present on $target" >&2
            return 1
        fi
    done
    GET_TASK_ALLOW_ABSENT="yes"
}

verify_hardened_runtime() {
    local target info
    local targets=("$APP_PATH" "$APP_EXECUTABLE")
    if [[ -d "$PREVIEW_PATH" ]]; then
        targets+=("$PREVIEW_PATH")
    fi
    for target in "${targets[@]}"; do
        info="$(codesign -dvv "$target" 2>&1)"
        if ! grep -Eq 'flags=0x[0-9a-fA-F]+\([^)]*runtime[^)]*\)' <<<"$info"; then
            echo "error: hardened runtime flag missing on $target" >&2
            printf '%s\n' "$info" >&2
            return 1
        fi
    done
    HARDENED_RUNTIME_VERIFIED="yes"
}

verify_sparkle_public_key() {
    python3 - "$APP_PATH/Contents/Info.plist" "$PUBLIC_KEY" "$VERSION" <<'PY'
import plistlib
import sys
from pathlib import Path

info_path = Path(sys.argv[1])
expected_key = sys.argv[2]
expected_version = sys.argv[3]
info = plistlib.loads(info_path.read_bytes())
actual_key = (info.get("SUPublicEDKey") or "").strip()
feed_url = (info.get("SUFeedURL") or "").strip()
short_version = (info.get("CFBundleShortVersionString") or "").strip()
bundle_version = (info.get("CFBundleVersion") or "").strip()
if actual_key != expected_key:
    raise SystemExit(
        f"Info.plist SUPublicEDKey mismatch: got {actual_key!r}, expected {expected_key!r}"
    )
if not feed_url.startswith("https://melopresto.com/"):
    raise SystemExit(f"Info.plist SUFeedURL unexpected: {feed_url!r}")
if info.get("SUVerifyUpdateBeforeExtraction") is not True:
    raise SystemExit("Info.plist SUVerifyUpdateBeforeExtraction must be true")
if short_version != expected_version:
    raise SystemExit(
        f"Info.plist CFBundleShortVersionString mismatch: got {short_version!r}, expected {expected_version!r}"
    )
if bundle_version != expected_version:
    raise SystemExit(
        f"Info.plist CFBundleVersion mismatch: got {bundle_version!r}, expected {expected_version!r}"
    )
PY
    if [[ ! -d "$APP_PATH/Contents/Frameworks/Sparkle.framework" ]]; then
        echo "error: Sparkle.framework must be bundled in the direct-download macOS build" >&2
        return 1
    fi
    SPARKLE_PUBLIC_KEY_PRESENT="yes"
}

verify_cloud_off_bundle() {
    local build_dir="$BUILD_DIR"
    source "$ROOT/tools/lib/store-profile-checks.sh"
    local cloud_val update_val
    cloud_val="$(effective_define "MUSE_MODULE_CLOUD" "$framework_config_h" "$app_config_h")"
    update_val="$(effective_define "MUSE_MODULE_UPDATE" "$framework_config_h" "$app_config_h")"
    if [[ "$cloud_val" != "OFF" ]]; then
        echo "error: MUSE_MODULE_CLOUD is $cloud_val (expected OFF) in direct-download macOS build" >&2
        return 1
    fi
    if [[ "$update_val" != "ON" ]]; then
        echo "error: MUSE_MODULE_UPDATE is $update_val (expected ON) in direct-download macOS build" >&2
        return 1
    fi
    if [[ -e "$APP_PATH/Contents/Frameworks/QtNetworkAuth.framework" ]]; then
        echo "error: QtNetworkAuth.framework must not be bundled in a cloud-off build" >&2
        return 1
    fi
    python3 "$ROOT/tools/lib/check-store-endpoints.py" "$APP_EXECUTABLE"
    CLOUD_OFF_VERIFIED="yes"
}

echo "Signing nested code"
if [[ -n "$SIGNING_IDENTITY" ]]; then
    SIGNING_STATUS="DEVELOPER-ID:$SIGNING_IDENTITY"
    echo "signing status: Developer ID identity supplied"
else
    SIGNING_STATUS="ADHOC-UNSIGNED"
    echo "signing status: ADHOC-UNSIGNED (no Developer ID identity supplied)"
fi

# Sign Mach-O files before their containing bundles. The identity is passed
# only to codesign and is never copied into an artifact or log file.
while IFS= read -r -d '' candidate; do
    if [[ -L "$candidate" ]]; then
      continue
    fi
    case "$candidate" in
      */Sparkle.framework/Sparkle)
        continue
        ;;
    esac
    if is_bundle_main_executable "$candidate"; then
      continue
    fi
    if is_macho "$candidate"; then
      sign_code "$candidate"
    fi
done < <(find "$APP_PATH/Contents" -type f -print0)

while IFS= read -r -d '' bundle; do
    case "$bundle" in
        */Sparkle.framework)
            # Sparkle.framework contains nested updater/XPC bundles, so the
            # symlink root is ambiguous to codesign. Sign the concrete
            # framework version and its nested bundles instead.
            if [[ -d "$bundle/Versions/B" ]]; then
                sign_code "$bundle/Versions/B"
            fi
            continue
            ;;
    esac
    sign_code "$bundle"
done < <(find "$APP_PATH/Contents" -depth -type d \( -name '*.framework' -o -name '*.xpc' -o -name '*.app' \) -print0)

if [[ -d "$PREVIEW_PATH" ]]; then
    sign_code "$PREVIEW_PATH" "$ROOT/buildscripts/packaging/macOS/preview-entitlements.plist"
fi
sign_code "$APP_PATH" "$ROOT/buildscripts/packaging/macOS/entitlements.plist"
codesign -vvv --deep --strict "$APP_PATH"
codesign -vvv --strict "$APP_EXECUTABLE"
if [[ -d "$PREVIEW_PATH" ]]; then
    codesign -vvv --deep --strict "$PREVIEW_PATH"
fi

verify_no_get_task_allow
verify_sparkle_public_key
verify_cloud_off_bundle
if [[ -n "$SIGNING_IDENTITY" ]]; then
    verify_hardened_runtime
fi

python3 "$ROOT/tools/melo/check_score_identity.py" --app "$APP_PATH" --require-preview

# AppWindow.qml lives in src/appshell. A scan limited to src/app left
# the signed application unable to load QtQuick.Controls.
bash "$ROOT/tools/release/check-macos-pairing.sh" "$APP_PATH" "$OUTPUT_DIR/pairing-startup"

echo "Headless startup check"
env -u QT_QPA_PLATFORM "$APP_EXECUTABLE" --version > "$OUTPUT_DIR/version.txt" 2>&1
cat "$OUTPUT_DIR/version.txt"

DMG_SUFFIX=""
if [[ -z "$SIGNING_IDENTITY" ]]; then
    DMG_SUFFIX="-unsigned"
fi
DMG_PATH="$OUTPUT_DIR/MeloPresto-Score-${VERSION}-macos-arm64${DMG_SUFFIX}.dmg"
VOLUME_NAME="MeloPrestoScore"

echo "Creating headless DMG"
app_mb="$(du -sm "$APP_PATH" | awk '{print $1}')"
dmg_size_mb=$(( app_mb + 128 ))
if (( dmg_size_mb < 650 )); then
    dmg_size_mb=650
fi
hdiutil create -size "${dmg_size_mb}m" -fs HFS+ -volname "$VOLUME_NAME" "$UNCOMPRESSED_DMG" >/dev/null
VOLUME="$(mktemp -d "$OUTPUT_DIR/mount.XXXXXX")"
ATTACH_OUTPUT="$(hdiutil attach -nobrowse -mountpoint "$VOLUME" "$UNCOMPRESSED_DMG")"
DEVICE="$(printf '%s\n' "$ATTACH_OUTPUT" | awk '$1 ~ /^\/dev\// && $2 == "Apple_HFS" {print $1; exit}')"
if [[ -z "$DEVICE" ]]; then
    DEVICE="$(printf '%s\n' "$ATTACH_OUTPUT" | awk '$1 ~ /^\/dev\// {print $1; exit}')"
fi
if [[ -z "$DEVICE" || ! -d "$VOLUME" || "$ATTACH_OUTPUT" != *"$VOLUME"* ]]; then
    echo "could not mount the generated DMG" >&2
    hdiutil detach "$VOLUME" >/dev/null 2>&1 || hdiutil detach -force "$VOLUME" >/dev/null 2>&1 || true
    rmdir "$VOLUME" 2>/dev/null || true
    exit 1
fi
ditto "$APP_PATH" "$VOLUME/MeloPresto Score.app"
ln -s /Applications "$VOLUME/Applications"
sync
hdiutil detach "$DEVICE" >/dev/null || hdiutil detach "$VOLUME" >/dev/null
rmdir "$VOLUME"
hdiutil convert "$UNCOMPRESSED_DMG" -format UDZO -o "$DMG_PATH" >/dev/null
rm -f "$UNCOMPRESSED_DMG"

if [[ -n "$SIGNING_IDENTITY" ]]; then
    echo "Signing DMG"
    sign_code "$DMG_PATH"
    codesign -vvv --deep --strict "$DMG_PATH"

    if [[ -z "$NOTARY_KEY_ID" || -z "$NOTARY_ISSUER_ID" ]]; then
        echo "No notarization credentials (MACOS_NOTARY_KEY_ID/MACOS_NOTARY_ISSUER_ID) supplied."
        echo "Stopping cleanly after Developer ID signing. App and DMG are signed but not notarized/stapled."
        NOTARIZATION_STATUS="SKIPPED-NO-CREDENTIALS"
        STAPLE_STATUS="SKIPPED"
    else
        echo "Developer ID identity present; proceeding to notarization"
        if notarize_and_staple "$APP_PATH" "$DMG_PATH"; then
            NOTARIZATION_STATUS="ACCEPTED"
            STAPLE_STATUS="STAPLED-VALIDATED"
            CODESIGN_DEEP_STRICT="yes"
            SPCTL_NOTARIZED_DEVELOPER_ID="yes"
        else
            echo "Notarization, stapling or Gatekeeper assessment failed." >&2
            exit 1
        fi
    fi
else
    echo "No Developer ID Application identity found (security find-identity -v -p codesigning returned none, and none was passed with --signing-identity)."
    echo "Stopping cleanly before notarization. App and DMG remain ADHOC-UNSIGNED and are not publishable."
    NOTARIZATION_STATUS="SKIPPED-NO-IDENTITY"
    STAPLE_STATUS="SKIPPED"
fi

APPCAST_PATH="$OUTPUT_DIR/appcast.xml"
ARCHIVE_NAME="$(basename "$DMG_PATH")"
ARCHIVE_URL="https://melopresto.com/updates/score/$ARCHIVE_NAME"
ARCHIVE_LENGTH="$(wc -c < "$DMG_PATH" | tr -d ' ')"
APPCAST_SIGNATURE=""
APPCAST_STATUS=""

if [[ "$UNSIGNED_REQUESTED" -eq 0 && -n "${MELO_SPARKLE_PRIVATE_KEY:-}" && -x "$SPARKLE_SIGN_UPDATE" ]]; then
    echo "Signing appcast entry with the supplied private-key environment value"
    APPCAST_SIGNATURE="$(printf '%s' "$MELO_SPARKLE_PRIVATE_KEY" | "$SPARKLE_SIGN_UPDATE" --ed-key-file - -p "$DMG_PATH")"
    if printf '%s' "$MELO_SPARKLE_PRIVATE_KEY" | "$SPARKLE_SIGN_UPDATE" --verify --ed-key-file - "$DMG_PATH" "$APPCAST_SIGNATURE" >/dev/null 2>&1; then
        APPCAST_STATUS="SIGNED-WITH-ENVIRONMENT-KEY"
        APPCAST_VERIFIED="yes"
    else
        echo "error: Sparkle signature from the environment key failed self-verification" >&2
        exit 1
    fi
elif [[ "$UNSIGNED_REQUESTED" -eq 0 && -x "$SPARKLE_SIGN_UPDATE" ]]; then
    echo "Trying Sparkle keychain account '$SPARKLE_KEYCHAIN_ACCOUNT'"
    if APPCAST_SIGNATURE="$("$SPARKLE_SIGN_UPDATE" --account "$SPARKLE_KEYCHAIN_ACCOUNT" -p "$DMG_PATH")"; then
        if "$SPARKLE_SIGN_UPDATE" --verify --account "$SPARKLE_KEYCHAIN_ACCOUNT" "$DMG_PATH" "$APPCAST_SIGNATURE" >/dev/null 2>&1; then
            APPCAST_STATUS="SIGNED-WITH-KEYCHAIN-ACCOUNT"
            APPCAST_VERIFIED="yes"
        else
            echo "error: Sparkle signature from the keychain account failed self-verification" >&2
            exit 1
        fi
    else
        APPCAST_STATUS="UNSIGNED-RELEASE-CANDIDATE"
        APPCAST_SIGNATURE="UNSIGNED-RELEASE-CANDIDATE"
        echo "warning: Sparkle keychain signing unavailable; appcast is non-publishable" >&2
    fi
else
    APPCAST_STATUS="UNSIGNED-RELEASE-CANDIDATE"
    APPCAST_SIGNATURE="UNSIGNED-RELEASE-CANDIDATE"
    echo "appcast status: UNSIGNED-RELEASE-CANDIDATE (no private key read)"
fi

python3 - "$APPCAST_PATH" "$VERSION" "$RELEASE_NOTES_URL" "$ARCHIVE_URL" "$ARCHIVE_LENGTH" "$APPCAST_SIGNATURE" "$PUBLIC_KEY" "$APPCAST_STATUS" <<'PY'
import datetime
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

appcast, version, notes, url, length, signature, public_key, status = sys.argv[1:]
sparkle = "http://www.andymatuschak.org/xml-namespaces/sparkle"
ET.register_namespace("sparkle", sparkle)
path = Path(appcast)

if path.exists():
    tree = ET.parse(path)
    root = tree.getroot()
    channel = root.find("channel")
    if channel is None:
        raise SystemExit("appcast has no channel")
else:
    root = ET.Element("rss", {"version": "2.0", f"{{{sparkle}}}schemaVersion": "2.0"})
    channel = ET.SubElement(root, "channel")
    ET.SubElement(channel, "title").text = "MeloPresto™ Score updates"
    ET.SubElement(channel, "link").text = "https://melopresto.com/updates/score/"
    tree = ET.ElementTree(root)

for candidate in channel.findall("item"):
    if f"{{{sparkle}}}channel" in candidate.attrib:
        raise SystemExit("beta channels are not permitted in the direct-download appcast")

item = None
for candidate in channel.findall("item"):
    if candidate.findtext(f"{{{sparkle}}}version") == version:
        item = candidate
        break
if item is None:
    item = ET.Element("item")
    ET.SubElement(item, f"{{{sparkle}}}version").text = version
    ET.SubElement(item, f"{{{sparkle}}}shortVersionString").text = version
    ET.SubElement(item, "title").text = f"MeloPresto™ Score {version}"
    ET.SubElement(item, "description").text = f"Direct-download macOS release candidate ({status})"
    ET.SubElement(item, f"{{{sparkle}}}releaseNotesLink").text = notes
    ET.SubElement(item, "pubDate").text = datetime.datetime.now(datetime.timezone.utc).strftime("%a, %d %b %Y %H:%M:%S GMT")
    channel.insert(0, item)
else:
    item.find("description").text = f"Direct-download macOS release candidate ({status})"
    release_notes = item.find(f"{{{sparkle}}}releaseNotesLink")
    if release_notes is None:
        release_notes = ET.SubElement(item, f"{{{sparkle}}}releaseNotesLink")
    release_notes.text = notes

for enclosure in list(item.findall("enclosure")):
    if enclosure.get(f"{{{sparkle}}}os") == "macos":
        item.remove(enclosure)

ET.SubElement(item, "enclosure", {
    "url": url,
    "length": length,
    "type": "application/octet-stream",
    f"{{{sparkle}}}version": version,
    f"{{{sparkle}}}shortVersionString": version,
    f"{{{sparkle}}}edSignature": signature,
    f"{{{sparkle}}}os": "macos",
})

comment = f" Public EdDSA key validated against the app identity: {public_key}. Status: {status}. "
root.insert(0, ET.Comment(comment))
tree.write(path, encoding="utf-8", xml_declaration=True)
PY

if [[ "$APPCAST_VERIFIED" == yes ]]; then
    python3 - "$APPCAST_PATH" "$ARCHIVE_URL" "$APPCAST_SIGNATURE" <<'PY'
import sys
import xml.etree.ElementTree as ET

appcast_path, expected_url, expected_sig = sys.argv[1:4]
sparkle = "http://www.andymatuschak.org/xml-namespaces/sparkle"
tree = ET.parse(appcast_path)
enclosures = tree.findall(".//enclosure")
matched = False
for enc in enclosures:
    if enc.get(f"{{{sparkle}}}os") == "macos":
        sig = (enc.get(f"{{{sparkle}}}edSignature") or "").strip()
        url = (enc.get("url") or "").strip()
        if not sig or sig.startswith("UNSIGNED-") or sig != expected_sig:
            raise SystemExit(f"Invalid Sparkle edSignature in {appcast_path}")
        if url != expected_url:
            raise SystemExit(f"Unexpected enclosure url in {appcast_path}: {url!r}")
        matched = True
if not matched:
    raise SystemExit(f"Missing macOS enclosure in {appcast_path}")
PY
fi

publishable_flag=$(
    [[ "$SIGNING_STATUS" == DEVELOPER-ID:* && \
       "$NOTARIZATION_STATUS" == ACCEPTED && \
       "$STAPLE_STATUS" == STAPLED-VALIDATED && \
       "$CODESIGN_DEEP_STRICT" == yes && \
       "$SPCTL_NOTARIZED_DEVELOPER_ID" == yes && \
       "$HARDENED_RUNTIME_VERIFIED" == yes && \
       "$GET_TASK_ALLOW_ABSENT" == yes && \
       "$CLOUD_OFF_VERIFIED" == yes && \
       "$SPARKLE_PUBLIC_KEY_PRESENT" == yes && \
       "$APPCAST_STATUS" != UNSIGNED-* && \
       "$APPCAST_VERIFIED" == yes ]] && echo yes || echo no
)

cat > "$OUTPUT_DIR/signing-status.txt" <<EOF
app-signing=$SIGNING_STATUS
notarization=$NOTARIZATION_STATUS
stapling=$STAPLE_STATUS
codesign-deep-strict=$CODESIGN_DEEP_STRICT
spctl-notarized-developer-id=$SPCTL_NOTARIZED_DEVELOPER_ID
hardened-runtime=$HARDENED_RUNTIME_VERIFIED
get-task-allow-absent=$GET_TASK_ALLOW_ABSENT
cloud-off-verified=$CLOUD_OFF_VERIFIED
sparkle-public-ed-key=$SPARKLE_PUBLIC_KEY_PRESENT
appcast-signing=$APPCAST_STATUS
appcast-verified=$APPCAST_VERIFIED
publishable=$publishable_flag
EOF

shasum -a 256 "$DMG_PATH" "$APPCAST_PATH" "$OUTPUT_DIR/version.txt" > "$OUTPUT_DIR/SHA256SUMS.txt"
echo "Artifacts:"
cat "$OUTPUT_DIR/SHA256SUMS.txt"
echo "DMG: $DMG_PATH"
echo "Appcast: $APPCAST_PATH"
echo "Signing status: $SIGNING_STATUS; notarization: $NOTARIZATION_STATUS; stapling: $STAPLE_STATUS; appcast status: $APPCAST_STATUS; appcast verified: $APPCAST_VERIFIED"
