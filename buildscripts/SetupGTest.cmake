# SPDX-License-Identifier: GPL-3.0-only

# Score searches buildscripts before the framework's CMake modules. Keep the
# framework runner intact, but enter our scratch directory before it starts Qt,
# logging or GoogleTest. This also covers binaries run directly from an IDE.
include(${MUSE_FRAMEWORK_SRC_PATH}/testing/gtest.cmake)
set_property(SOURCE "${MUSE_FRAMEWORK_SRC_PATH}/testing/gmain.cpp"
             APPEND PROPERTY COMPILE_DEFINITIONS main=scoreFrameworkTestMain)
target_sources(${MODULE_TEST} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/tests/scoretestmain.cpp")
set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/tests/scoretestmain.cpp"
                            PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
