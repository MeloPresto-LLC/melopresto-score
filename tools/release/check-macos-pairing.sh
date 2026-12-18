#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Exercise normal startup. --version never loads the main window or starts MIDI.
set -euo pipefail
app="$(cd "${1:?path to the staged application}" && pwd -P)"
run="${2:?fresh directory for the isolated launch}"
contents="$app/Contents"
for module in Resources/qml_mu/QtQuick/Controls/{qmldir,libqtquickcontrols2plugin.dylib} \
              PlugIns/{tls/libqsecuretransportbackend,networkinformation/libqapplenetworkinformation}.dylib; do
    [[ -s "$contents/$module" ]] || { echo "Missing Qt module: $module" >&2; exit 1; }
done
mkdir "$run"
cd "$run"
export HOME="$PWD/home" CFFIXED_USER_HOME="$PWD/home" XDG_CACHE_HOME="$PWD/cache"
export XDG_CONFIG_HOME="$PWD/config" XDG_DATA_HOME="$PWD/data"
mkdir "$HOME"
unset QT_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH QT_QPA_PLATFORM DYLD_FRAMEWORK_PATH DYLD_LIBRARY_PATH
# Deny network operations so even an obsolete binary cannot expose UDP 5504.
sandbox-exec -p '(version 1)(allow default)(deny network*)' "$contents/MacOS/mscore" > startup.log 2>&1 &
pid=$!
stop() {
    kill -TERM "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
}
trap stop EXIT
for i in {1..60}; do
    kill -0 "$pid" 2>/dev/null || { echo "Score quit during startup" >&2; exit 1; }
    if lsof -nP -p "$pid" > loaded.txt &&
        grep -F "$contents/" loaded.txt | grep -F "/libqtquickcontrols2plugin.dylib" > controls.txt; then
        sleep 3
        kill -0 "$pid"
        if grep -E '::startNativeLink|UDP port 5504|failed to load component' startup.log; then
            echo "Score opened pairing or failed to load its interface at startup" >&2
            exit 1
        fi
        echo "Score loaded bundled Qt Quick Controls without starting Jammer input"
        exit 0
    fi
    sleep 0.5
done
echo "Bundled Qt Quick Controls never loaded" >&2
exit 1
