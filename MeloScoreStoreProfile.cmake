# SPDX-License-Identifier: GPL-3.0-only
# MeloPresto Score store-channel build profile.

# Store channels use their platform's updater. They must never contain the
# direct-download updater or the retained generic updater module.
set(MELO_SCORE_STORE_PROFILE ON CACHE BOOL "Build for a store channel" FORCE)
set(MELO_DIRECT_DOWNLOAD_UPDATER OFF CACHE BOOL "Enable direct-download updater" FORCE)
set(MUSE_MODULE_UPDATE OFF CACHE BOOL "Build the retained generic updater module" FORCE)
set(MUSE_MODULE_UPDATE_API OFF CACHE BOOL "Build the retained generic updater API" FORCE)
set(MUSE_MODULE_UPDATE_QML OFF CACHE BOOL "Build the retained generic updater QML" FORCE)
set(MUSE_MODULE_UPDATE_TESTS OFF CACHE BOOL "Build updater tests" FORCE)
set(MELO_DIRECT_DOWNLOAD_PLIST_ENTRIES "")

# Store builds are expected to contact no MeloPresto update endpoint. The
# store itself supplies update discovery and installation.
set(MELO_SCORE_EXPECTED_NETWORK_ENDPOINTS "none (store-managed updater)" CACHE INTERNAL "")
