# Build-time policy check for store profiles.
get_filename_component(_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(READ "${_repo_root}/MeloScoreStoreProfile.cmake" _profile)
file(READ "${_repo_root}/CMakeLists.txt" _root_cmake)
file(READ "${_repo_root}/buildscripts/packaging/macOS/Info.plist.in" _plist_template)

if (NOT _profile MATCHES "MELO_DIRECT_DOWNLOAD_UPDATER[ \t\n]+OFF")
    message(FATAL_ERROR "Store profile does not force the direct-download updater OFF")
endif()
if (_profile MATCHES "MeloSparkle|MeloWinSparkle|Sparkle[.]framework|WinSparkle[.]dll")
    message(FATAL_ERROR "Store profile mentions a direct-download updater target")
endif()
if (NOT _root_cmake MATCHES "MELO_SCORE_STORE_PROFILE")
    message(FATAL_ERROR "Top-level CMake does not expose the store-profile gate")
endif()
if (NOT _plist_template MATCHES "MELO_DIRECT_DOWNLOAD_PLIST_ENTRIES")
    message(FATAL_ERROR "macOS bundle metadata is not conditional on the direct-download profile")
endif()
if (_profile MATCHES "SUFeedURL|SUPublicEDKey|SUVerifyUpdateBeforeExtraction")
    message(FATAL_ERROR "Store profile contains direct-download Sparkle metadata")
endif()

if (DEFINED MELO_SCORE_BUILD_DIR AND EXISTS "${MELO_SCORE_BUILD_DIR}/CMakeCache.txt")
    file(READ "${MELO_SCORE_BUILD_DIR}/CMakeCache.txt" _cache)
    if (NOT _cache MATCHES "MELO_DIRECT_DOWNLOAD_UPDATER:BOOL=OFF")
        message(FATAL_ERROR "Configured store build did not force the direct-download updater OFF")
    endif()
    if (NOT _cache MATCHES "MUSE_MODULE_UPDATE:BOOL=OFF")
        message(FATAL_ERROR "Configured store build did not disable the generic updater module")
    endif()

    foreach (_generated_file
            "${MELO_SCORE_BUILD_DIR}/build.ninja"
            "${MELO_SCORE_BUILD_DIR}/CMakeFiles/rules.ninja")
        if (EXISTS "${_generated_file}")
            file(READ "${_generated_file}" _generated_content)
            if (_generated_content MATCHES "MeloSparkle|MeloWinSparkle|Sparkle[.]framework|WinSparkle|directdownloadupdater")
                message(FATAL_ERROR "Store build generated updater references in ${_generated_file}")
            endif()
        endif()
    endforeach()

    if (DEFINED MELO_SCORE_BINARY AND EXISTS "${MELO_SCORE_BINARY}")
        find_program(_nm NAMES nm llvm-nm)
        if (_nm)
            execute_process(
                COMMAND "${_nm}" -g "${MELO_SCORE_BINARY}"
                RESULT_VARIABLE _nm_result
                OUTPUT_VARIABLE _nm_output
                ERROR_VARIABLE _nm_error
            )
            if (NOT _nm_result EQUAL 0)
                message(FATAL_ERROR "Could not inspect store binary: ${_nm_error}")
            endif()
            string(TOLOWER "${_nm_output}" _symbols)
            if (_symbols MATCHES "sparkle")
                message(FATAL_ERROR "Store binary contains Sparkle symbols: ${MELO_SCORE_BINARY}")
            endif()
        endif()
    endif()
endif()
message(STATUS "Store profile updater gate passed: no Sparkle or WinSparkle targets")
