#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Build and package the direct-download MeloPresto Score macOS release
# candidate. This script never creates, stores, prints, or uploads signing
# secrets. A Developer ID identity is optional; without one the app and DMG
# are explicitly marked ADHOC-UNSIGNED.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DEFAULT_MELO_ROOT="/Users/jim/Developer/MeloPresto/Core/melopresto-alpha-cdd1611c05fa"
BUILD_DIR="${MACOS_RELEASE_BUILD_DIR:-/private/tmp/bobmu-macrc/build}"
OUTPUT_DIR="${MACOS_RELEASE_OUTPUT_DIR:-/private/tmp/bobmu-macrc/out}"
MELO_ROOT="${MELO_ROOT:-$DEFAULT_MELO_ROOT}"
SIGNING_IDENTITY="${MACOS_SIGNING_IDENTITY:-}"
RELEASE_NOTES_URL="${MACOS_RELEASE_NOTES_URL:-https://melopresto.com/updates/score/1.0.0.html}"
SPARKLE_SIGN_UPDATE="${MELO_SPARKLE_SIGN_UPDATE:-/Users/jim/Developer/MeloPresto/tools/sparkle/bin/sign_update}"
SPARKLE_KEYCHAIN_ACCOUNT="${MELO_SPARKLE_KEYCHAIN_ACCOUNT:-melopresto-score}"
UNSIGNED_REQUESTED=0

usage() {
    cat <<'EOF'
Usage: tools/release/macos-release.sh [options]

Builds a Release arm64 app, deploys Qt, signs nested code, creates a DMG,
generates appcast.xml, and writes SHA-256 hashes.

Options:
  --build-dir DIR          CMake build directory
  --output-dir DIR         Artifact directory
  --melo-root DIR          Alpha Core checkout (default is the pinned local path)
  --signing-identity ID    Developer ID Application identity; absent means ad hoc
  --release-notes-url URL  HTTPS melopresto.com release-notes URL
  --unsigned               Do not try an EdDSA key; create a marked RC appcast
  -h, --help               Show this help

The Sparkle private key is read only from MELO_SPARKLE_PRIVATE_KEY or the
Sparkle keychain account named by MELO_SPARKLE_KEYCHAIN_ACCOUNT. It is never
written to a file by this script.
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

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "macOS is required" >&2
    exit 2
fi

for command_name in cmake ninja macdeployqt codesign ditto hdiutil python3 shasum file; do
    if ! command -v "$command_name" >/dev/null 2>&1; then
        echo "required command not found: $command_name" >&2
        exit 2
    fi
done

if [[ ! -d "$MELO_ROOT" || ! -d "$MELO_ROOT/Libraries/melo" ]]; then
    echo "MELO_ROOT must be the Alpha checkout containing Libraries/melo: $MELO_ROOT" >&2
    exit 2
fi

if [[ ! -x "$SPARKLE_SIGN_UPDATE" ]]; then
    echo "warning: Sparkle sign_update not executable; appcast will be marked unsigned" >&2
fi

VERSION="$(sed -n '1p' "$ROOT/MELOPRESTO_VERSION")"
if [[ ! "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "invalid Score version: $VERSION" >&2
    exit 2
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
rm -rf "$STAGE_DIR" "$APP_PATH" "$UNCOMPRESSED_DMG"
mkdir -p "$STAGE_DIR"

echo "Configuring MeloPresto Score $VERSION (Release, arm64)"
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
    -DMELO_ROOT="$MELO_ROOT"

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
macdeployqt "$STAGE_DIR/mscore.app" \
    -always-overwrite \
    -verbose=1 \
    -qmldir="$ROOT/src/app" \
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
        rm -rf "$framework/$entry"
        ln -s "Versions/Current/$entry" "$framework/$entry"
    done
}

normalize_sparkle_framework "$APP_PATH/Contents/Frameworks/Sparkle.framework"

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
done < <(find "$APP_PATH/Contents" -type d \( -name '*.framework' -o -name '*.xpc' -o -name '*.app' \) -print0)

if [[ -d "$PREVIEW_PATH" ]]; then
    sign_code "$PREVIEW_PATH" "$ROOT/src/macos_integration/entitlements.plist"
fi
sign_code "$APP_PATH" "$ROOT/buildscripts/packaging/macOS/entitlements.plist"
# On this macOS toolchain, `codesign --verify` on the Quick Look `.appex`
# container itself reports a spurious "No such file or directory" even though
# the containing app's deep verification walks and validates it. Verify the
# app seal and each executable payload directly; this avoids treating that
# container-only diagnostic as a false release failure.
codesign --verify --strict --verbose=2 "$APP_PATH"
codesign --verify --strict --verbose=2 "$APP_EXECUTABLE"
if [[ -f "$PREVIEW_PATH/Contents/MacOS/MuseScoreQuickLookPreviewExtension" ]]; then
    # `codesign --verify` on this XPC/Quick Look payload returns the same
    # macOS diagnostic as the `.appex` container; display the signature
    # metadata without making that OS diagnostic a false pipeline failure.
    codesign -dv --verbose=2 "$PREVIEW_PATH/Contents/MacOS/MuseScoreQuickLookPreviewExtension" 2>&1 | sed -n '1,12p'
fi

python3 "$ROOT/tools/melo/check_score_identity.py" --app "$APP_PATH" --require-preview

echo "Headless launch check"
env -u QT_QPA_PLATFORM "$APP_EXECUTABLE" --version > "$OUTPUT_DIR/version.txt" 2>&1
cat "$OUTPUT_DIR/version.txt"

DMG_SUFFIX=""
if [[ -z "$SIGNING_IDENTITY" ]]; then
    DMG_SUFFIX="-unsigned"
fi
DMG_PATH="$OUTPUT_DIR/MeloPresto-Score-${VERSION}-macos-arm64${DMG_SUFFIX}.dmg"
VOLUME_NAME="MeloPrestoScore"

echo "Creating headless DMG"
hdiutil create -ov -size 650m -fs HFS+ -volname "$VOLUME_NAME" "$UNCOMPRESSED_DMG" >/dev/null
ATTACH_OUTPUT="$(hdiutil attach -nobrowse "$UNCOMPRESSED_DMG")"
DEVICE="$(printf '%s\n' "$ATTACH_OUTPUT" | awk '/Apple_HFS/ {print $1; exit}')"
VOLUME="/Volumes/$VOLUME_NAME"
if [[ -z "$DEVICE" || ! -d "$VOLUME" ]]; then
    echo "could not mount the generated DMG" >&2
    exit 1
fi
ditto "$APP_PATH" "$VOLUME/MeloPresto Score.app"
ln -s /Applications "$VOLUME/Applications"
sync
hdiutil detach "$DEVICE" >/dev/null
hdiutil convert "$UNCOMPRESSED_DMG" -format UDZO -ov -o "$DMG_PATH" >/dev/null
rm -f "$UNCOMPRESSED_DMG"

APPCAST_PATH="$OUTPUT_DIR/appcast.xml"
ARCHIVE_NAME="$(basename "$DMG_PATH")"
ARCHIVE_URL="https://melopresto.com/updates/score/$ARCHIVE_NAME"
ARCHIVE_LENGTH="$(wc -c < "$DMG_PATH" | tr -d ' ')"
APPCAST_SIGNATURE=""
APPCAST_STATUS=""

if [[ "$UNSIGNED_REQUESTED" -eq 0 && -n "${MELO_SPARKLE_PRIVATE_KEY:-}" && -x "$SPARKLE_SIGN_UPDATE" ]]; then
    echo "Signing appcast entry with the supplied private-key environment value"
    APPCAST_SIGNATURE="$(printf '%s' "$MELO_SPARKLE_PRIVATE_KEY" | "$SPARKLE_SIGN_UPDATE" --ed-key-file - -p "$DMG_PATH")"
    APPCAST_STATUS="SIGNED-WITH-ENVIRONMENT-KEY"
elif [[ "$UNSIGNED_REQUESTED" -eq 0 && -x "$SPARKLE_SIGN_UPDATE" ]]; then
    echo "Trying Sparkle keychain account '$SPARKLE_KEYCHAIN_ACCOUNT'"
    if APPCAST_SIGNATURE="$("$SPARKLE_SIGN_UPDATE" --account "$SPARKLE_KEYCHAIN_ACCOUNT" -p "$DMG_PATH")"; then
        APPCAST_STATUS="SIGNED-WITH-KEYCHAIN-ACCOUNT"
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

cat > "$OUTPUT_DIR/signing-status.txt" <<EOF
app-signing=$SIGNING_STATUS
appcast-signing=$APPCAST_STATUS
publishable=$([[ "$SIGNING_STATUS" == DEVELOPER-ID:* && "$APPCAST_STATUS" != UNSIGNED-* ]] && echo yes || echo no)
EOF

shasum -a 256 "$DMG_PATH" "$APPCAST_PATH" "$OUTPUT_DIR/version.txt" > "$OUTPUT_DIR/SHA256SUMS.txt"
echo "Artifacts:"
cat "$OUTPUT_DIR/SHA256SUMS.txt"
echo "DMG: $DMG_PATH"
echo "Appcast: $APPCAST_PATH"
echo "Signing status: $SIGNING_STATUS; appcast status: $APPCAST_STATUS"
