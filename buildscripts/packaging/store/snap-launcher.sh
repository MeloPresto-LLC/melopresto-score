#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu

# Keep the deployer's library paths local to the snap and use a writable user
# directory; do not run the upstream portable installer/updater.
export LD_LIBRARY_PATH="$SNAP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export XDG_DATA_DIRS="$SNAP/share:/usr/local/share:/usr/share${XDG_DATA_DIRS:+:$XDG_DATA_DIRS}"
export QT_PLUGIN_PATH="$SNAP/plugins"
export QML2_IMPORT_PATH="$SNAP/qml"
if [ -f "$SNAP/share/alsa/alsa.conf" ]; then
    export ALSA_CONFIG_DIR="$SNAP/share/alsa"
    export ALSA_CONFIG_PATH="$SNAP/share/alsa/alsa.conf"
fi
exec "$SNAP/bin/mscoreportable" "$@"
