/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2023 MuseScore Limited and others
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

import Muse.UiComponents
import MuseScore.Preferences

import "internal"

PreferencesPage {
    id: root

    SaveAndPublishPreferencesModel {
        id: preferencesModel
    }

    Component.onCompleted: {
        preferencesModel.load()
    }

    Column {
        width: parent.width
        spacing: root.sectionsSpacing

        CheckBox {
            text: preferencesModel.warnWhenSavingNotationLabel
            checked: preferencesModel.warnOnMeloSave
            onClicked: preferencesModel.warnOnMeloSave = !checked
            navigation.panel: NavigationPanel {
                name: "MeloSaveWarning"
                section: root.navigationSection
                order: root.navigationOrderStart
            }
            navigation.name: "MeloSaveWarning"
            navigation.order: 1
        }

        AutoSaveSection {
            isAutoSaveEnabled: preferencesModel.isAutoSaveEnabled
            autoSaveInterval: preferencesModel.autoSaveInterval

            navigation.section: root.navigationSection
            navigation.order: root.navigationOrderStart + 1

            onAutoSaveEnabledChanged: function(enabled) {
                preferencesModel.isAutoSaveEnabled = enabled
            }

            onIntervalChanged: function(minutes) {
                preferencesModel.autoSaveInterval = minutes
            }
        }

        SeparatorLine {
            visible: api.cloudEnabled
        }

        SaveToCloudSection {
            visible: api.cloudEnabled
            enabled: api.cloudEnabled

            navigation.section: root.navigationSection
            navigation.order: root.navigationOrderStart + 2
        }

        SeparatorLine {
            visible: api.cloudEnabled
        }

        PublishMuseScoreComSection {
            visible: api.cloudEnabled
            enabled: api.cloudEnabled

            alsoShareAudioCom: preferencesModel.alsoShareAudioCom

            navigation.section: root.navigationSection
            navigation.order: root.navigationOrderStart + 3

            onAlsoShareAudioComChangeRequested: function(share) {
                preferencesModel.alsoShareAudioCom = share;
            }
        }
    }
}
