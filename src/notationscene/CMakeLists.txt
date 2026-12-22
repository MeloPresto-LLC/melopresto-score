# SPDX-License-Identifier: GPL-3.0-only
# MuseScore-Studio-CLA-applies
#
# MuseScore Studio
# Music Composition & Notation
#
# Copyright (C) 2025 MuseScore Limited and others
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
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

muse_create_module(notationscene)

# JiMS Tuning panel continuum figure (owner's own CC BY-SA 4.0 figure).
muse_module_add_qrc(notationscene melo_tuning.qrc)

target_sources(notationscene PRIVATE
    notationscenemodule.cpp
    notationscenemodule.h

    inotationsceneconfiguration.h
    iselectinstrumentscenario.h
    imidiinputoutputcontroller.h
    jammertransportcontroller.cpp
    jammertransportcontroller.h
    usbmidioutboundrouter.cpp
    usbmidioutboundrouter.h

    internal/notationsceneconfiguration.cpp
    internal/notationsceneconfiguration.h
    internal/midiinputoutputcontroller.cpp
    internal/midiinputoutputcontroller.h
    internal/notationactioncontroller.cpp
    internal/notationactioncontroller.h
    internal/notationuiactions.cpp
    internal/notationuiactions.h
    internal/notationactionsshortcutsmigrator.cpp
    internal/notationactionsshortcutsmigrator.h

    utilities/engravingitempreviewpainter.cpp
    utilities/engravingitempreviewpainter.h
    utilities/percussionutilities.cpp
    utilities/percussionutilities.h
)

add_subdirectory(widgets)

target_link_libraries(notationscene PRIVATE
    notation
    muse::ui
    Qt::Quick
    Qt::Network
    Qt::Widgets
)

if (MUE_BUILD_NOTATIONSCENE_QML)
    add_subdirectory(qml/MuseScore/NotationScene)
endif()
