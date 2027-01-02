# SPDX-License-Identifier: GPL-3.0-only
# MeloPresto Score store-channel build profile.
#
# App-store packaging is explicit. Keep local diagnostics and the compatible
# API stubs so Score import, export and local saves still work.

option(MELO_SCORE_STORE_BUILD "Build Score without cloud services, built-in updates, or crash uploads" OFF)
if (MELO_SCORE_STORE_PROFILE OR MELO_SCORE_STORE_BUILD)
    # Both public switches must select the same network and updater policy.
    set(MELO_SCORE_STORE_BUILD ON CACHE BOOL "Build without cloud, updater or crash uploads" FORCE)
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
endif()

# The store profile also disables cloud services and crash uploads, and
# suppresses upstream product promotions that are not controlled by a
# MUSE_MODULE_* flag.
if (MELO_SCORE_STORE_BUILD)
    set(MUSE_MODULE_CLOUD OFF)
    set(MUSE_MODULE_CLOUD_MUSESCORECOM OFF)
    set(MUSE_MODULE_UPDATE OFF)
    set(MUSE_MODULE_DIAGNOSTICS_CRASHPAD_CLIENT OFF)
    set(MUSE_MODULE_DIAGNOSTICS_CRASHREPORT_URL "")
    # MeloPresto Score does not ship MuseHub's MuseSampler engine; compiling the
    # module leaves Help → Diagnostics and Shortcuts entries users cannot use.
    set(MUSE_MODULE_MUSESAMPLER OFF CACHE BOOL "Build the MuseSampler module" FORCE)

    # musesounds/MuseHub update checks and promo links are not gated by a
    # MUSE_MODULE_* flag; they are gated at runtime by
    # muse::productPromotionsEnabled(), which buildscripts/melopresto_identity.cmake
    # already defaults ON via a plain option(). A plain option() can still be
    # flipped back OFF with -DMELO_SCORE_SUPPRESS_UPSTREAM_PROMOTIONS=OFF on the
    # command line. FORCE it ON whenever the store profile is on, so a store
    # build can never ship with that network path user- or packager-enabled.
    set(MELO_SCORE_SUPPRESS_UPSTREAM_PROMOTIONS ON CACHE BOOL
        "Suppress upstream product offers in MeloPresto Score" FORCE)
endif()
