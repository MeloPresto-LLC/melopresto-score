/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2021 MuseScore Limited and others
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
import QtQuick.Layouts

import Muse.Ui
import Muse.UiComponents
import MuseScore.Preferences

import "internal"

StyledDialogView {
    id: root

    title: qsTrc("preferences", "Preferences")

    contentWidth: 880
    contentHeight: 640
    resizable: true

    property string currentPageId: ""
    property var params: null

    // Give each page a visual parent and its initial properties together.
    // Keep pages alive when switching tabs so unapplied edits survive.
    property var pages: []

    Component.onCompleted: {
        preferencesModel.load(root.currentPageId)
        root.pages = preferencesModel.availablePages().filter(page => Boolean(page.path))
    }

    PreferencesModel {
        id: preferencesModel

        onUserAgreesToResetPreferences: {
            for (let i = 0; i < loaders.count; ++i) {
                const page = loaders.itemAt(i).item
                if (page) {
                    page.reset()
                }
            }

            Qt.callLater(preferencesModel.resetFactorySettings)
        }
    }

    ColumnLayout {
        anchors.fill: parent

        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true

            spacing: 0

            PreferencesMenu {
                id: menu

                Layout.fillHeight: true
                Layout.preferredWidth: 220

                navigation.section: root.navigationSection
                navigation.order: 1

                model: preferencesModel
            }

            SeparatorLine { orientation: Qt.Vertical }

            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: root.pages.findIndex(page => page.id === preferencesModel.currentPageId)

                Repeater {
                    id: loaders
                    model: root.pages

                    delegate: Loader {
                        required property int index
                        required property var modelData

                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        Component.onCompleted: {
                            const initial = {
                                navigationSection: root.navigationSection,
                                navigationOrderStart: (index + 1) * 100
                            }
                            if (modelData.id === root.currentPageId && root.params) {
                                Object.assign(initial, root.params)
                            }
                            setSource(Qt.resolvedUrl("../" + modelData.path), initial)
                        }

                        onLoaded: item.hideRequested.connect(function() { root.hide() })
                    }
                }
            }
        }

        SeparatorLine { }

        PreferencesButtonsPanel {
            id: buttonsPanel

            Layout.fillWidth: true
            Layout.preferredHeight: 70

            navigation.section: root.navigationSection
            navigation.order: 100000

            onRevertFactorySettingsRequested: {
                preferencesModel.askForConfirmationOfPreferencesReset()
            }

            onRejectRequested: {
                preferencesModel.cancel()
                root.reject()
            }

            onApplyRequested: {
                preferencesModel.apply()

                let ok = true
                for (let i = 0; i < loaders.count; ++i) {
                    const page = loaders.itemAt(i).item
                    if (page && !page.apply()) {
                        ok = false
                    }
                }

                if (ok) {
                    root.hide()
                }
            }
        }
    }
}
