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

import Muse.Ui
import Muse.UiComponents
import MuseScore.Preferences

// Built only with the cloud module.
Column {
    id: root

    property var preferencesModel
    property var navigationSection
    property int navigationOrderStart

    SeparatorLine { }

    SaveToCloudSection {
        navigation.section: root.navigationSection
        navigation.order: root.navigationOrderStart + 2
    }

    SeparatorLine { }

    PublishMuseScoreComSection {
        alsoShareAudioCom: root.preferencesModel.alsoShareAudioCom

        navigation.section: root.navigationSection
        navigation.order: root.navigationOrderStart + 3

        onAlsoShareAudioComChangeRequested: function(share) {
            root.preferencesModel.alsoShareAudioCom = share;
        }
    }
}
