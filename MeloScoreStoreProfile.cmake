# App-store packaging is explicit. Keep local diagnostics and the compatible
# API stubs so score import, export and local saves still work.
option(MELO_SCORE_STORE_BUILD "Build Score without cloud services, built-in updates, or crash uploads" OFF)
if (MELO_SCORE_STORE_BUILD)
    set(MUSE_MODULE_CLOUD OFF)
    set(MUSE_MODULE_CLOUD_MUSESCORECOM OFF)
    set(MUSE_MODULE_UPDATE OFF)
    set(MUSE_MODULE_DIAGNOSTICS_CRASHPAD_CLIENT OFF)
    set(MUSE_MODULE_DIAGNOSTICS_CRASHREPORT_URL "")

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
