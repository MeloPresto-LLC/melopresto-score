# SPDX-License-Identifier: GPL-3.0-only
# MuseScore-Studio-CLA-applies
#
# MeloStaff Milestone 1 — build and link the melo-musescore-bridge Rust
# staticlib from an explicit MeloPresto Kernel checkout. Fails clearly when the
# checkout, cargo, or the built ABI is missing; never vendors Rust build
# outputs into this repository.

function(setup_melo_bridge target)
    # Preserve the selected checkout across automatic CMake reconfiguration.
    # The environment supplies the initial default; -DMELO_ROOT changes an
    # existing build explicitly.
    if (NOT DEFINED MELO_ROOT)
        set(MELO_ROOT "$ENV{MELO_ROOT}")
    endif()
    if (NOT MELO_ROOT)
        message(FATAL_ERROR
                "Set -DMELO_ROOT=<path> or MELO_ROOT to the pinned Kernel checkout. Run tools/kernel/sync-kernel.py sync first.")
    endif()
    # github.workspace (and other Windows-native inputs) arrive with backslashes.
    # A raw backslash path embedded in generated cmake_install.cmake strings can
    # misparse as an escape sequence (e.g. "D:\a\..." -> invalid escape '\a'),
    # so normalize to CMake's forward-slash form before it is used anywhere else.
    # (file(TO_CMAKE_PATH) is unsuitable: on Unix hosts it treats ':' as a
    # PATH-list separator and would mangle the Windows drive letter.)
    string(REPLACE "\\" "/" MELO_ROOT "${MELO_ROOT}")
    set(MELO_ROOT "${MELO_ROOT}" CACHE PATH "MeloPresto Kernel checkout used by this build")
    # Check before configure-time Cargo builds and again on incremental Release builds.
    string(TOUPPER "${CMAKE_BUILD_TYPE}" build_type)
    if (build_type MATCHES "^(RELEASE|RELWITHDEBINFO|MINSIZEREL)$" OR CMAKE_CONFIGURATION_TYPES)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(verify_kernel "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../../tools/kernel/sync-kernel.py"
            verify --root "${MELO_ROOT}")
        if (NOT CMAKE_CONFIGURATION_TYPES)
            execute_process(COMMAND ${verify_kernel} COMMAND_ERROR_IS_FATAL ANY)
        endif()
        add_custom_target(verify_melo_kernel
            COMMAND "$<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:${verify_kernel}>"
            COMMAND_EXPAND_LISTS VERBATIM)
    endif()

    set(MELO_WORKSPACE "${MELO_ROOT}/Libraries/melo")
    set(MELO_BRIDGE_CRATE "${MELO_WORKSPACE}/crates/melo-musescore-bridge")

    if (NOT EXISTS "${MELO_BRIDGE_CRATE}/Cargo.toml")
        message(FATAL_ERROR
                "MeloPresto bridge crate not found at ${MELO_BRIDGE_CRATE}. "
                "Configure with -DMELO_ROOT=<path> to select a MeloPresto Kernel checkout containing "
                "crates/melo-musescore-bridge.")
    endif()

    find_program(CARGO_EXECUTABLE cargo HINTS "$ENV{HOME}/.cargo/bin")
    if (NOT CARGO_EXECUTABLE)
        message(FATAL_ERROR "cargo not found; install Rust to build the MeloPresto bridge.")
    endif()

    set(MELO_BRIDGE_LIB "${MELO_WORKSPACE}/target/release/${CMAKE_STATIC_LIBRARY_PREFIX}melo_musescore_bridge${CMAKE_STATIC_LIBRARY_SUFFIX}")
    execute_process(
        COMMAND ${CARGO_EXECUTABLE} build --locked --release -p melo-musescore-bridge
        WORKING_DIRECTORY ${MELO_WORKSPACE}
        RESULT_VARIABLE MELO_CARGO_RESULT
        OUTPUT_VARIABLE MELO_CARGO_OUT
        ERROR_VARIABLE MELO_CARGO_ERR)
    if (NOT MELO_CARGO_RESULT EQUAL 0)
        message(FATAL_ERROR "cargo build of melo-musescore-bridge failed:\n${MELO_CARGO_ERR}")
    endif()
    if (NOT EXISTS "${MELO_BRIDGE_LIB}")
        message(FATAL_ERROR "expected staticlib missing after build: ${MELO_BRIDGE_LIB}")
    endif()

    # Score owns the endpoint transport. It is a small GPL Rust staticlib so
    # the pinned Core checkout remains read-only; the Core bridge continues to
    # own the existing native note/session state below.
    set(MELO_SCORE_LINK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/melo/score-link")
    set(MELO_SCORE_LINK_TARGET_DIR "${CMAKE_BINARY_DIR}/melo-score-link-rust")
    set(MELO_SCORE_LINK_LIB "${MELO_SCORE_LINK_TARGET_DIR}/release/${CMAKE_STATIC_LIBRARY_PREFIX}melo_score_link${CMAKE_STATIC_LIBRARY_SUFFIX}")
    if (APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET)
        set(MELO_SCORE_LINK_CARGO_COMMAND ${CMAKE_COMMAND} -E env
            "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}" ${CARGO_EXECUTABLE})
    else()
        set(MELO_SCORE_LINK_CARGO_COMMAND ${CARGO_EXECUTABLE})
    endif()
    execute_process(
        COMMAND ${MELO_SCORE_LINK_CARGO_COMMAND} build --locked --release
                --manifest-path "${MELO_SCORE_LINK_ROOT}/Cargo.toml"
                --target-dir "${MELO_SCORE_LINK_TARGET_DIR}"
        RESULT_VARIABLE MELO_SCORE_LINK_CARGO_RESULT
        OUTPUT_VARIABLE MELO_SCORE_LINK_CARGO_OUT
        ERROR_VARIABLE MELO_SCORE_LINK_CARGO_ERR)
    if (NOT MELO_SCORE_LINK_CARGO_RESULT EQUAL 0)
        message(FATAL_ERROR "cargo build of melo-score-link failed:\n${MELO_SCORE_LINK_CARGO_ERR}")
    endif()
    if (NOT EXISTS "${MELO_SCORE_LINK_LIB}")
        message(FATAL_ERROR "expected Score link staticlib missing after build: ${MELO_SCORE_LINK_LIB}")
    endif()

    # Score USB transports (usbmuxd client, Android USB-MIDI SysEx envelope,
    # 5-state transport machine and 6-OS-pair diagnostics). Built alongside
    # melo-score-link into the Score build tree so the pinned Core checkout
    # stays read-only.
    set(MELO_SCORE_USB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/melo/score-usb")
    set(MELO_SCORE_USB_TARGET_DIR "${CMAKE_BINARY_DIR}/melo-score-usb-rust")
    set(MELO_SCORE_USB_LIB "${MELO_SCORE_USB_TARGET_DIR}/release/${CMAKE_STATIC_LIBRARY_PREFIX}melo_score_usb${CMAKE_STATIC_LIBRARY_SUFFIX}")
    execute_process(
        COMMAND ${MELO_SCORE_LINK_CARGO_COMMAND} build --locked --release
                --manifest-path "${MELO_SCORE_USB_ROOT}/Cargo.toml"
                --target-dir "${MELO_SCORE_USB_TARGET_DIR}"
        RESULT_VARIABLE MELO_SCORE_USB_CARGO_RESULT
        OUTPUT_VARIABLE MELO_SCORE_USB_CARGO_OUT
        ERROR_VARIABLE MELO_SCORE_USB_CARGO_ERR)
    if (NOT MELO_SCORE_USB_CARGO_RESULT EQUAL 0)
        message(FATAL_ERROR "cargo build of melo-score-usb failed:\n${MELO_SCORE_USB_CARGO_ERR}")
    endif()
    if (NOT EXISTS "${MELO_SCORE_USB_LIB}")
        message(FATAL_ERROR "expected Score USB staticlib missing after build: ${MELO_SCORE_USB_LIB}")
    endif()

    add_library(melo_musescore_bridge STATIC IMPORTED GLOBAL)
    add_library(melo_score_link STATIC IMPORTED GLOBAL)
    add_library(melo_score_usb STATIC IMPORTED GLOBAL)
    if (MSVC)
        # Cargo staticlibs leave Rust std, ring and network imports to the final linker.
        foreach(rust_lib IN ITEMS melo_musescore_bridge melo_score_link melo_score_usb)
            target_link_libraries(${rust_lib} INTERFACE advapi32 bcrypt crypt32 iphlpapi ntdll userenv ws2_32)
        endforeach()
    endif()
    # Cargo checks its complete dependency graph on every Score build. A
    # configure-only invocation leaves the imported archive stale after Rust
    # source edits, even when MELO_ROOT still selects the correct checkout.
    add_custom_target(melo_bridge_build
        COMMAND ${CARGO_EXECUTABLE} build --locked --release -p melo-musescore-bridge
        WORKING_DIRECTORY "${MELO_WORKSPACE}"
        BYPRODUCTS "${MELO_BRIDGE_LIB}"
        COMMENT "Checking the selected MeloPresto Kernel bridge"
        VERBATIM)
    if (TARGET verify_melo_kernel)
        add_dependencies(melo_bridge_build verify_melo_kernel)
    endif()
    add_dependencies(melo_musescore_bridge melo_bridge_build)
    add_dependencies(${target} melo_bridge_build)
    add_custom_target(melo_score_link_build
        COMMAND ${MELO_SCORE_LINK_CARGO_COMMAND} build --locked --release
                --manifest-path "${MELO_SCORE_LINK_ROOT}/Cargo.toml"
                --target-dir "${MELO_SCORE_LINK_TARGET_DIR}"
        BYPRODUCTS "${MELO_SCORE_LINK_LIB}"
        COMMENT "Checking the private Jammer-to-Score endpoint"
        VERBATIM)
    add_dependencies(melo_score_link melo_score_link_build)
    add_dependencies(${target} melo_score_link_build)
    add_custom_target(melo_score_usb_build
        COMMAND ${MELO_SCORE_LINK_CARGO_COMMAND} build --locked --release
                --manifest-path "${MELO_SCORE_USB_ROOT}/Cargo.toml"
                --target-dir "${MELO_SCORE_USB_TARGET_DIR}"
        BYPRODUCTS "${MELO_SCORE_USB_LIB}"
        COMMENT "Checking the Jammer-to-Score USB transport crate"
        VERBATIM)
    add_dependencies(melo_score_usb melo_score_usb_build)
    add_dependencies(${target} melo_score_usb_build)
    set_target_properties(melo_musescore_bridge PROPERTIES
                          IMPORTED_LOCATION "${MELO_BRIDGE_LIB}"
                          INTERFACE_INCLUDE_DIRECTORIES "${MELO_BRIDGE_CRATE}/include")
    set_target_properties(melo_score_link PROPERTIES
                          IMPORTED_LOCATION "${MELO_SCORE_LINK_LIB}"
                          INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/melo")
    set_target_properties(melo_score_usb PROPERTIES
                          IMPORTED_LOCATION "${MELO_SCORE_USB_LIB}"
                          INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/melo")
    # The receiver profiles are data the application loads: installed beside
    # its other data, read when a synthesizer plug-in is opened.
    install(DIRECTORY "${MELO_ROOT}/sdk/realtime-export/profiles/"
            DESTINATION "${Mscore_SHARE_NAME}${Mscore_INSTALL_NAME}melo_profiles"
            FILES_MATCHING PATTERN "*.json" PATTERN "schema.json" EXCLUDE)
    target_include_directories(${target} PRIVATE "${MELO_BRIDGE_CRATE}/include")
    target_link_libraries(${target} PRIVATE melo_musescore_bridge PUBLIC melo_score_link melo_score_usb)
    message(STATUS "MeloPresto bridge linked from ${MELO_BRIDGE_LIB}")
endfunction()
