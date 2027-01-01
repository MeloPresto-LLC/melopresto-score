/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2027 MeloPresto LLC and others
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
import QtQuick

import Muse.Cloud
import MuseScore.Project

// Built only with the cloud module.
CloudScoresView {
    id: root

    property var scoresPageModel
    property var searchField
    property var refreshButton

    anchors.fill: parent

    viewType: scoresPageModel.viewType
    searchText: searchField.searchText

    onCreateNewScoreRequested: {
        scoresPageModel.createNewScore()
    }

    onOpenScoreRequested: function(scorePath, displayName) {
        Qt.callLater(scoresPageModel.openScore, scorePath, displayName)
    }

    onRevealInFileBrowserRequested: function(scorePath) {
        Qt.callLater(scoresPageModel.revealInFileBrowser, scorePath)
    }

    onViewOnlineRequested: function(scoreId) {
        Qt.callLater(scoresPageModel.viewOnline, scoreId)
    }

    onDeleteScoreRequested: function(scoreId, scoreName) {
        Qt.callLater(scoresPageModel.deleteScore, scoreId, scoreName)
    }

    Connections {
        target: root.refreshButton

        function onClicked() {
            root.refresh()
        }
    }
}
