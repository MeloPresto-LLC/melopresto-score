#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu

# Keep the deployer's library paths local to the snap and use a writable user
# directory; do not run the upstream portable installer/updater.
export LD_LIBRARY_PATH="$SNAP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export XDG_DATA_DIRS="$SNAP/share:/usr/local/share:/usr/share${XDG_DATA_DIRS:+:$XDG_DATA_DIRS}"
# linuxdeploy expects the desktop's graphics libraries. Under strict
# confinement they come from the core22 GNOME content provider instead.
platform="$SNAP/gnome-platform/usr"
if [ -d "$platform" ]; then
    lib="$platform/lib/x86_64-linux-gnu"
    export LD_LIBRARY_PATH="$LD_LIBRARY_PATH:$lib:$lib/pulseaudio:$platform/lib"
    export XDG_DATA_DIRS="$XDG_DATA_DIRS:$platform/share"
    export XKB_CONFIG_ROOT="$platform/share/X11/xkb"
    export LIBGL_DRIVERS_PATH="$lib/dri"
    export __EGL_VENDOR_LIBRARY_DIRS="/var/lib/snapd/lib/glvnd/egl_vendor.d:$platform/share/glvnd/egl_vendor.d"
    export FONTCONFIG_PATH="$SNAP/gnome-platform/etc/fonts"
    export FONTCONFIG_FILE="$FONTCONFIG_PATH/fonts.conf"

    # A headless X server can advertise GLX without a GPU. Avoid the
    # emulated OpenGL crash there, respecting explicit Qt backend choices.
    if [ ! -d /dev/dri ] && [ ! -e /dev/nvidiactl ] &&
        [ -z "${QT_QUICK_BACKEND:-}" ] && [ -z "${QSG_RHI_BACKEND:-}" ]; then
        export QT_QUICK_BACKEND=software
    fi
fi
export QT_PLUGIN_PATH="$SNAP/plugins"
export QML2_IMPORT_PATH="$SNAP/qml"
if [ -f "$SNAP/share/alsa/alsa.conf" ]; then
    export ALSA_CONFIG_DIR="$SNAP/share/alsa"
    export ALSA_CONFIG_PATH="$SNAP/share/alsa/alsa.conf"
fi
exec "$SNAP/bin/mscoreportable" "$@"
