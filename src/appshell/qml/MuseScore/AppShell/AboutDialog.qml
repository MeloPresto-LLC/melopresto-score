/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2021-2024 MuseScore Limited and others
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

import MuseScore.AppShell

StyledDialogView {
    id: root

    title: qsTrc("appshell/about", "About %1").arg(Qt.application.displayName)

    // Sized to the text, so that the licence notice and the OK button are never cut off.
    // If the screen is too short, the text scrolls and the button stays in place.
    contentHeight: content.y + content.implicitHeight + layout.spacing
                   + buttons.implicitHeight + buttons.Layout.bottomMargin
    contentWidth: 480

    AboutModel {
        id: aboutModel
    }

    ColumnLayout {
        id: layout

        anchors.fill: parent
        spacing: 30

        StyledFlickable {
            Layout.fillWidth: true
            Layout.fillHeight: true

            contentWidth: width
            contentHeight: content.y + content.implicitHeight

            ColumnLayout {
                id: content

                x: 40
                y: 36
                width: root.contentWidth - 2 * x

                spacing: 32

                Image {
                    id: logo
                    Layout.alignment: Qt.AlignHCenter

                    source: "qrc:/melo/icons/score.svg"
                    sourceSize: Qt.size(100, 100)

                    MouseArea {
                        anchors.fill: parent

                        property int clickCount: 0

                        onClicked: {
                            clickCount++

                            if (clickCount % 3 == 0) {
                                aboutModel.toggleDevMode()
                            }
                        }
                    }
                }

                Column {
                    spacing: 8
                    Layout.fillWidth: true

                    StyledTextLabel {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: Qt.application.displayName + " " + Qt.application.version
                              + (aboutModel.isStableRelease() ? "" : " " + qsTrc("appshell/about", "(Development)"))
                              + "\n" + qsTrc("appshell/about", "Based on MuseScore Studio %1.\nModified by MeloPresto LLC, %2.")
                                  .arg(aboutModel.upstreamVersion()).arg(aboutModel.modificationDate())
                        font: ui.theme.bodyBoldFont
                    }

                    Row {
                        spacing: 4
                        anchors.horizontalCenter: parent.horizontalCenter

                        StyledTextLabel {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTrc("appshell/about", "Revision:") + " " + aboutModel.museScoreRevision()
                        }

                        FlatButton {
                            anchors.verticalCenter: parent.verticalCenter
                            icon: IconCode.COPY

                            onClicked: {
                                aboutModel.copyRevisionToClipboard()
                            }
                        }
                    }
                }

                StyledTextLabel {
                    Layout.fillWidth: true
                    text: {
                        return qsTrc("appshell/about", "Published by %1 · <a href=\"https://%2\">%2</a>")
                               .arg(Qt.application.organization).arg(Qt.application.domain)
                               + "<br>" + qsTrc("appshell/about", "Based on <a href=\"https://musescore.org\">MuseScore Studio</a>.")
                    }
                    wrapMode: Text.WordWrap
                }

                StyledTextLabel {
                    Layout.fillWidth: true
                    visible: api.cloudEnabled

                    text: qsTrc("appshell/about", "For upstream service privacy information, see the MuseScore <a href=\"%1\">privacy policy</a>.")
                          .arg(aboutModel.museScorePrivacyPolicyUrl().url)

                    wrapMode: Text.WordWrap
                }

                StyledTextLabel {
                    Layout.fillWidth: true
                    text: qsTrc("appshell/about", "Copyright © 1999-2026 MuseScore Limited and others.\nPublished under the <a href=\"%1\">GNU General Public License version 3</a>.")
                          .arg("https://www.gnu.org/licenses/gpl-3.0.html")
                          .replace("\n", "<br>")

                    wrapMode: Text.WordWrap
                }
            }
        }

        RowLayout {
            id: buttons

            Layout.alignment: Qt.AlignRight
            Layout.rightMargin: 16
            Layout.bottomMargin: 16

            spacing: 12

            FlatButton {
                text: qsTrc("global", "OK")

                onClicked: {
                    root.hide()
                }
            }
        }
    }
}
