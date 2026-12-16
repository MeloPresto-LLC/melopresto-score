# SPDX-License-Identifier: GPL-3.0-only
# MuseScore-Studio-CLA-applies
#
# MuseScore Studio
# Music Composition & Notation
#
# Copyright (C) 2026 MuseScore Limited and others
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License version 3 as
# published by the Free Software Foundation.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <https://www.gnu.org/licenses/>.

muse_create_module(muse_update ALIAS muse::update)

target_sources(muse_update PRIVATE
    updatemodule.cpp
    updatemodule.h
    updatetypes.h
    updateerrors.h
    iupdateconfiguration.h
    iappupdatescenario.h
    iappupdateservice.h

    internal/updateconfiguration.cpp
    internal/updateconfiguration.h
    internal/updateuiactions.cpp
    internal/updateuiactions.h
    internal/updateactioncontroller.cpp
    internal/updateactioncontroller.h
    internal/appupdatescenario.cpp
    internal/appupdatescenario.h
    internal/appupdateservice.cpp
    internal/appupdateservice.h
)

if (MELO_DIRECT_DOWNLOAD_UPDATER)
    target_compile_definitions(muse_update PRIVATE MELO_DIRECT_DOWNLOAD_UPDATER)
    target_include_directories(muse_update PRIVATE ${PROJECT_BINARY_DIR})
    target_sources(muse_update PRIVATE
        directdownloadupdater.h
    )
    if (OS_IS_MAC)
        # AppKit and Sparkle require Objective-C++, even in C++ unity builds.
        set_source_files_properties(directdownloadupdater_mac.mm PROPERTIES
            SKIP_UNITY_BUILD_INCLUSION ON
            SKIP_PRECOMPILE_HEADERS ON
        )
        target_sources(muse_update PRIVATE directdownloadupdater_mac.mm)
        target_link_libraries(muse_update PRIVATE MeloSparkle)
    elseif(OS_IS_WIN)
        target_sources(muse_update PRIVATE directdownloadupdater_win.cpp)
        target_link_libraries(muse_update PRIVATE MeloWinSparkle)
    endif()
endif()

if (MUSE_QT_SUPPORT)
    target_link_libraries(muse_update PRIVATE Qt::Concurrent)
endif()

if (MUSE_MODULE_UPDATE_TESTS)
    add_subdirectory(tests)
endif()

if (MUSE_MODULE_UPDATE_QML)
    add_subdirectory(qml/Muse/Update)
endif()
