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
rm -f "$appdir/AppRun" "$appdir/bin/portable-utils" "$appdir/usr" "$appdir/$desktop" "$appdir/$icon"
bash buildscripts/packaging/store/check-staged-package.sh "$appdir"
mkdir -p "$appdir/meta/gui"
cp LICENSE.txt "$appdir/LICENSE.txt"
cp share/icons/melopresto/MeloPrestoScore.png "$appdir/meta/gui/icon.png"
cp buildscripts/packaging/store/score.desktop "$appdir/meta/gui/score.desktop"
install -m 755 buildscripts/packaging/store/snap-launcher.sh "$appdir/score-launcher"
sed "s/@VERSION@/$version/g" buildscripts/packaging/store/snap.yaml.in > "$appdir/meta/snap.yaml"

# Run a version-only smoke test directly against the finished payload. This
# validates bundled runtime loading but does not exercise snapd confinement.
SNAP="$appdir" SNAP_USER_DATA="$build" QT_QPA_PLATFORM=offscreen "$appdir/score-launcher" --long-version

snap pack "$appdir" "$out"
package="$out/melopresto-score_${version}_amd64.snap"
test -s "$package"
manifest="$(unsquashfs -cat "$package" meta/snap.yaml)"
grep -Fx "confinement: strict" <<< "$manifest"
grep -Fx "grade: devel" <<< "$manifest"
grep -Fx "version: '$version'" <<< "$manifest"
unsquashfs -cat "$package" score-launcher >/dev/null
