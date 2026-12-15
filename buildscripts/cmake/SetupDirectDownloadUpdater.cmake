# SPDX-License-Identifier: GPL-3.0-only

if (MELO_SCORE_STORE_PROFILE)
    message(FATAL_ERROR "MELO_DIRECT_DOWNLOAD_UPDATER cannot be enabled in a store profile")
endif()

set(MELO_SPARKLE_VERSION "2.11.0")
set(MELO_SPARKLE_URL "https://github.com/sparkle-project/Sparkle/releases/download/2.11.0/Sparkle-2.11.0.tar.xz")
set(MELO_SPARKLE_SHA256 "34940e60a4f8a0b1c3bcbb8a6ecc15a0708b55d0b667e9a3bfc732df354bb89e")
set(MELO_WINSPARKLE_VERSION "0.9.4")
set(MELO_WINSPARKLE_URL "https://github.com/vslavik/winsparkle/releases/download/v0.9.4/WinSparkle-0.9.4.zip")
set(MELO_WINSPARKLE_SHA256 "6037df37fc263bd1650a1c4949681a9d40ffe991d01f35892a406cb5d103c976")

# Keep the network policy explicit for packaging and release audits. The
# direct-download updater follows only the appcast and release URLs generated
# from the melopresto.com product identity.
set(MELO_SCORE_EXPECTED_NETWORK_ENDPOINTS
    "melopresto.com only (direct-download appcast and release artifacts)"
    CACHE INTERNAL "")

function(melo_verify_cached_archive archive expected_sha256 component)
    if (EXISTS "${archive}")
        file(SHA256 "${archive}" actual_sha256)
        if (NOT actual_sha256 STREQUAL expected_sha256)
            message(FATAL_ERROR
                "Cached ${component} archive has SHA-256 ${actual_sha256}; "
                "expected ${expected_sha256}: ${archive}")
        endif()
    endif()
endfunction()

set(MELO_DIRECT_DOWNLOAD_PUBLIC_KEY_FILE
    "${PROJECT_SOURCE_DIR}/keys/melopresto-sparkle-ed25519.public")
if (NOT EXISTS "${MELO_DIRECT_DOWNLOAD_PUBLIC_KEY_FILE}")
    message(FATAL_ERROR "Missing direct-download updater public key: ${MELO_DIRECT_DOWNLOAD_PUBLIC_KEY_FILE}")
endif()
file(STRINGS "${MELO_DIRECT_DOWNLOAD_PUBLIC_KEY_FILE}" MELO_DIRECT_DOWNLOAD_PUBLIC_KEY_FROM_FILE LIMIT_COUNT 1)
string(STRIP "${MELO_DIRECT_DOWNLOAD_PUBLIC_KEY_FROM_FILE}" MELO_DIRECT_DOWNLOAD_PUBLIC_KEY_FROM_FILE)
if (NOT "${MELO_DIRECT_DOWNLOAD_PUBLIC_KEY_FROM_FILE}" STREQUAL "${MELO_DIRECT_DOWNLOAD_PUBLIC_KEY}")
    message(FATAL_ERROR "The committed Sparkle public key does not match the product identity")
endif()

# The macOS bundle advertises the feed only in the direct-download profile.
# Store-channel bundles use their platform's updater and must not carry these
# Sparkle metadata keys.
set(MELO_DIRECT_DOWNLOAD_PLIST_ENTRIES
    "\t<key>SUFeedURL</key>\n\t<string>${MELO_DIRECT_DOWNLOAD_APPCAST_URL}</string>\n\t<key>SUPublicEDKey</key>\n\t<string>${MELO_DIRECT_DOWNLOAD_PUBLIC_KEY}</string>\n\t<key>SUVerifyUpdateBeforeExtraction</key>\n\t<true/>"
)

configure_file(
    "${PROJECT_SOURCE_DIR}/src/framework/update/direct_download_update_config.h.in"
    "${PROJECT_BINARY_DIR}/direct_download_update_config.h"
    @ONLY
)

if (OS_IS_MAC)
    set(MELO_SPARKLE_ROOT "" CACHE PATH "Sparkle.framework directory (optional local override)")
    if (NOT MELO_SPARKLE_ROOT)
        set(_sparkle_dir "${CMAKE_BINARY_DIR}/_deps/sparkle-${MELO_SPARKLE_VERSION}")
        set(_sparkle_archive "${CMAKE_BINARY_DIR}/_deps/Sparkle-${MELO_SPARKLE_VERSION}.tar.xz")
        file(MAKE_DIRECTORY "${_sparkle_dir}")
        melo_verify_cached_archive("${_sparkle_archive}" "${MELO_SPARKLE_SHA256}" "Sparkle")
        if (NOT EXISTS "${_sparkle_archive}")
            file(DOWNLOAD "${MELO_SPARKLE_URL}" "${_sparkle_archive}"
                EXPECTED_HASH "SHA256=${MELO_SPARKLE_SHA256}"
                STATUS _sparkle_download_status)
            list(GET _sparkle_download_status 0 _sparkle_download_code)
            if (NOT _sparkle_download_code EQUAL 0)
                message(FATAL_ERROR "Sparkle download failed: ${_sparkle_download_status}")
            endif()
        endif()
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E tar xf "${_sparkle_archive}"
            WORKING_DIRECTORY "${_sparkle_dir}"
            RESULT_VARIABLE _sparkle_extract_result
        )
        if (NOT _sparkle_extract_result EQUAL 0)
            message(FATAL_ERROR "Sparkle extraction failed")
        endif()
        set(MELO_SPARKLE_ROOT "${_sparkle_dir}/Sparkle.framework")
    endif()

    if (NOT EXISTS "${MELO_SPARKLE_ROOT}/Headers/Sparkle.h")
        message(FATAL_ERROR "Sparkle.framework is incomplete: ${MELO_SPARKLE_ROOT}")
    endif()
    add_library(MeloSparkle SHARED IMPORTED GLOBAL)
    set_target_properties(MeloSparkle PROPERTIES
        IMPORTED_LOCATION "${MELO_SPARKLE_ROOT}/Versions/B/Sparkle"
        INTERFACE_INCLUDE_DIRECTORIES "${MELO_SPARKLE_ROOT}/Headers"
        INTERFACE_COMPILE_OPTIONS "-F${MELO_SPARKLE_ROOT}/.."
        INTERFACE_LINK_OPTIONS "-F${MELO_SPARKLE_ROOT}/..;-framework;Sparkle"
    )
elseif (OS_IS_WIN)
    set(MELO_WINSPARKLE_ROOT "" CACHE PATH "WinSparkle release directory (optional local override)")
    if (NOT MELO_WINSPARKLE_ROOT)
        set(_winsparkle_dir "${CMAKE_BINARY_DIR}/_deps/winsparkle-${MELO_WINSPARKLE_VERSION}")
        set(_winsparkle_archive "${CMAKE_BINARY_DIR}/_deps/WinSparkle-${MELO_WINSPARKLE_VERSION}.zip")
        file(MAKE_DIRECTORY "${_winsparkle_dir}")
        melo_verify_cached_archive("${_winsparkle_archive}" "${MELO_WINSPARKLE_SHA256}" "WinSparkle")
        if (NOT EXISTS "${_winsparkle_archive}")
            file(DOWNLOAD "${MELO_WINSPARKLE_URL}" "${_winsparkle_archive}"
                EXPECTED_HASH "SHA256=${MELO_WINSPARKLE_SHA256}"
                STATUS _winsparkle_download_status)
            list(GET _winsparkle_download_status 0 _winsparkle_download_code)
            if (NOT _winsparkle_download_code EQUAL 0)
                message(FATAL_ERROR "WinSparkle download failed: ${_winsparkle_download_status}")
            endif()
        endif()
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E tar xf "${_winsparkle_archive}"
            WORKING_DIRECTORY "${_winsparkle_dir}"
            RESULT_VARIABLE _winsparkle_extract_result
        )
        if (NOT _winsparkle_extract_result EQUAL 0)
            message(FATAL_ERROR "WinSparkle extraction failed")
        endif()
        set(MELO_WINSPARKLE_ROOT "${_winsparkle_dir}/WinSparkle-${MELO_WINSPARKLE_VERSION}")
    endif()

    if (CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_winsparkle_arch "x64")
    else()
        set(_winsparkle_arch "Win32")
    endif()
    set(_winsparkle_lib_dir "${MELO_WINSPARKLE_ROOT}/${_winsparkle_arch}/Release")
    if (NOT EXISTS "${MELO_WINSPARKLE_ROOT}/include/winsparkle.h"
        OR NOT EXISTS "${_winsparkle_lib_dir}/WinSparkle.lib")
        message(FATAL_ERROR "WinSparkle release is incomplete: ${MELO_WINSPARKLE_ROOT}")
    endif()
    add_library(MeloWinSparkle SHARED IMPORTED GLOBAL)
    set_target_properties(MeloWinSparkle PROPERTIES
        IMPORTED_IMPLIB "${_winsparkle_lib_dir}/WinSparkle.lib"
        IMPORTED_LOCATION "${_winsparkle_lib_dir}/WinSparkle.dll"
        INTERFACE_INCLUDE_DIRECTORIES "${MELO_WINSPARKLE_ROOT}/include"
    )
else()
    message(FATAL_ERROR "Direct-download updater is supported only on macOS and Windows")
endif()
