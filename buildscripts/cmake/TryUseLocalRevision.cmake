
if (MUSESCORE_REVISION STREQUAL "")
    if(EXISTS "${PROJECT_SOURCE_DIR}/local_build_revision.env")
        file(READ "${PROJECT_SOURCE_DIR}/local_build_revision.env" MUSESCORE_REVISION)
        STRING(REGEX REPLACE "\n" "" MUSESCORE_REVISION "${MUSESCORE_REVISION}")
    endif()
endif()

# Release builds name their source revision (About, --long-version).
if (MUSESCORE_REVISION STREQUAL "" AND MUSE_APP_BUILD_MODE STREQUAL "release"
        AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
    find_package(Git QUIET)
    if (Git_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" rev-parse --short=10 HEAD
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE MUSESCORE_REVISION
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    endif()
    if (MUSESCORE_REVISION STREQUAL "")
        message(WARNING "No source revision found; About and --long-version will not show one")
    endif()
endif()
