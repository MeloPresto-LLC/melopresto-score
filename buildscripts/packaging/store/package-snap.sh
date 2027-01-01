#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

repo="$PWD"
source "$HOME/build_tools/environment.sh"
version="$(tr -d '\r\n' < MELOPRESTO_VERSION)"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
build="$repo/build.store-snap"
out="$repo/store-artifacts"
mkdir -p "$out"
cmake -S . -B "$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$build/stage" \
    -DMUSE_APP_BUILD_MODE=release \
    -DMUSESCORE_BUILD_CONFIGURATION=app -DMELO_SCORE_STORE_BUILD=ON \
    -DMUE_DOWNLOAD_SOUNDFONT=OFF -DMUSE_MODULE_AUDIO_EXPORT=OFF \
    -DMUSE_APP_INSTALL_SUFFIX=portable
bash buildscripts/packaging/store/check-store-linkage.sh "$build"
cmake --build "$build"
cmake --install "$build"

# CMake rewrites the portable install prefix and writes its full path here.
appdir="$(cat "$build/PREFIX.txt")"
[[ "$appdir" == "$build/"*.AppDir && -d "$appdir" ]]
binary="$appdir/bin/mscoreportable"
test -x "$binary"
bash tools/check-store-profile.sh "$build" "$binary"

# linuxdeploy's automatic AppDir discovery expects an FHS "usr/bin" etc.
# layout plus a desktop file and icon at the AppDir root, but our portable
# install is flat (bin/, share/, ...). Bridge the two conventions the same
# way upstream's "ninja_build.sh -t appimage" target does, or linuxdeploy
# finds nothing to bundle and linuxdeploy-plugin-qt fails with
# "Could not find Qt modules to deploy".
ln -sf . "$appdir/usr"
desktop="org.musescore.MuseScoreportable.desktop"
icon="mscoreportable.png"
cp "$appdir/share/applications/$desktop" "$appdir/$desktop"
cp "$appdir/share/icons/hicolor/128x128/apps/$icon" "$appdir/$icon"

# Reuse the existing runtime-dependency staging, not AppImage assembly or
# self-update. Build runner only: AppImage binaries are not shipped.
env -u UPDATE_INFORMATION APPIMAGE_EXTRACT_AND_RUN=1 MELO_APPDIR_ONLY=1 \
    bash buildscripts/ci/linux/tools/make_appimage.sh "$appdir" unused.AppImage x86_64

# linuxdeploy omits libasound.so.2 via the AppImage excludelist, and the core22
# base snap does not provide libasound2 or /usr/share/alsa. Stage both so ALSA
# MIDI (snd_seq_open) works inside strict confinement when the alsa plug is
# connected.
if [[ ! -f "$appdir/lib/libasound.so.2" ]]; then
    libasound_path="$("$appdir/bin/findlib" libasound.so.2)"
    test -f "$libasound_path"
    mkdir -p "$appdir/lib"
    cp -L "$libasound_path" "$appdir/lib/libasound.so.2"
fi
if [[ -d /usr/share/alsa ]]; then
    mkdir -p "$appdir/share"
    cp -a /usr/share/alsa "$appdir/share/alsa"
fi
test -s "$appdir/lib/libasound.so.2"
test -s "$appdir/share/alsa/alsa.conf"

rm -f "$appdir/AppRun" "$appdir/bin/portable-utils" "$appdir/usr" "$appdir/$desktop" "$appdir/$icon"
bash buildscripts/packaging/store/check-staged-package.sh "$appdir"
mkdir -p "$appdir/meta/gui" "$appdir/gnome-platform"
cp LICENSE.txt "$appdir/LICENSE.txt"
cp share/icons/melopresto/MeloPrestoScore.png "$appdir/meta/gui/icon.png"
cp buildscripts/packaging/store/score.desktop "$appdir/meta/gui/score.desktop"
install -m 755 buildscripts/packaging/store/snap-launcher.sh "$appdir/score-launcher"
sed "s/@VERSION@/$version/g" buildscripts/packaging/store/snap.yaml.in > "$appdir/meta/snap.yaml"

# Run a version-only smoke test directly against the finished payload. This
# validates bundled runtime loading but does not exercise snapd confinement.
version_output="$(SNAP="$appdir" SNAP_USER_DATA="$build" QT_QPA_PLATFORM=offscreen "$appdir/score-launcher" --long-version)"
printf '%s\n' "$version_output"
# A development-mode build reports itself as an unstable prerelease.
case "$version_output" in
    *"Unstable Prerelease"*|*Development*) echo "Snap is not a release-mode build" >&2; exit 1 ;;
    *"Music Score Editor; Version"*) ;;
    *) echo "Unexpected --long-version output" >&2; exit 1 ;;
esac

# Check the entire payload, including symlinks copied in by linuxdeploy and ALSA.
python3 - "$appdir" <<'PY'
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve(strict=True)
for link in root.rglob("*"):
    if not link.is_symlink():
        continue
    target = link.readlink()
    if target.is_absolute() or not link.exists() or not link.resolve().is_relative_to(root):
        sys.exit(f"Invalid snap symlink: {link.relative_to(root)} -> {target}")
PY

snap pack "$appdir" "$out"
package="$out/melopresto-score_${version}_amd64.snap"
test -s "$package"
manifest="$(unsquashfs -cat "$package" meta/snap.yaml)"
grep -Fx "confinement: strict" <<< "$manifest"
grep -Fx "grade: stable" <<< "$manifest"
grep -Fx "version: '$version'" <<< "$manifest"
# The store reads desktop entries from meta/gui. Only snapcraft.yaml accepts
# an app-level desktop key, which snap pack silently passes through.
if grep -Eq '^[[:space:]]*desktop[[:space:]]*:' <<< "$manifest"; then
    echo "Unexpected desktop key in meta/snap.yaml" >&2
    exit 1
fi
unsquashfs -cat "$package" meta/gui/score.desktop >/dev/null
if grep -Eqi "CI candidate|not a store release" <<< "$manifest"; then
    echo "Snap manifest still contains candidate/non-release description wording" >&2
    exit 1
fi
unsquashfs -cat "$package" score-launcher >/dev/null
snap_contents="$(unsquashfs -l "$package")"
grep -Fq "squashfs-root/lib/libasound.so.2" <<< "$snap_contents"
grep -Fq "squashfs-root/share/alsa/alsa.conf" <<< "$snap_contents"
if grep -iq 'NetworkAuth' <<< "$snap_contents"; then
    echo "Unexpected QtNetworkAuth library in snap payload" >&2
    exit 1
fi
snap_verify_dir="$(mktemp -d "$build/snap-endpoint-verify.XXXXXX")"
unsquashfs -f -d "$snap_verify_dir" "$package" bin/mscoreportable >/dev/null
python3 tools/lib/check-store-endpoints.py "$snap_verify_dir/bin/mscoreportable"
