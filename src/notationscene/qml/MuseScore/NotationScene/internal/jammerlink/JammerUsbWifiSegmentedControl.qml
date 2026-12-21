// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls

import Muse.Ui
import Muse.UiComponents

// The USB | Wi-Fi segmented control: a row of two ToolButton items with
// checkable: true in an exclusive ButtonGroup, styled to Score's brand
// chrome rather than Qt Quick Controls' default look. Selecting a segment
// starts that transport immediately; there is no separate Connect button,
// and no Bluetooth segment.
Item {
    id: root

    property string selectedTransport: "None" // "None" | "USB" | "Wi-Fi"
    property NavigationPanel navigationPanel: null
    property int navigationRowStart: 0

    signal transportSelected(string transport)

    implicitWidth: 260
    implicitHeight: 42

    JammerLinkTokens { id: tokens }

    Accessible.role: Accessible.Grouping
    Accessible.name: qsTrc("notation", "Receive from")

    Rectangle {
        id: track
        anchors.fill: parent
        radius: height * 0.22
        color: tokens.bone
        border.width: 1.5
        border.color: tokens.rosewood
    }

    Row {
        anchors.fill: parent
        anchors.margins: track.border.width
        spacing: 0

        ButtonGroup { id: exclusiveGroup }

        Repeater {
            model: [
                { value: "USB", label: qsTrc("notation", "USB"), iconKind: "usb" },
                { value: "Wi-Fi", label: qsTrc("notation", "Wi-Fi"), iconKind: "wifi" }
            ]

            delegate: ToolButton {
                id: segment

                required property var modelData
                required property int index

                readonly property bool isSelected: root.selectedTransport === modelData.value

                width: (track.width - 2 * track.border.width) / 2
                height: track.height - 2 * track.border.width

                checkable: true
                checked: isSelected
                ButtonGroup.group: exclusiveGroup

                focusPolicy: Qt.StrongFocus
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData.label
                Accessible.checked: isSelected

                onClicked: root.transportSelected(modelData.value)

                background: Rectangle {
                    radius: Math.max(track.radius - track.border.width, 0)
                    color: segment.isSelected ? tokens.rosewood : tokens.bone
                    // Square off the inner edge so the two segments read as one track.
                    Rectangle {
                        width: parent.radius
                        height: parent.height
                        color: parent.color
                        x: segment.index === 0 ? parent.width - width : 0
                    }
                    Rectangle {
                        visible: segment.index === 0
                        anchors.right: parent.right
                        width: 1
                        height: parent.height
                        color: tokens.rosewood
                        opacity: 0.4
                    }
                }

                contentItem: Row {
                    spacing: 6
                    anchors.centerIn: parent

                    JammerTransportIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        kind: segment.modelData.iconKind
                        ink: segment.isSelected ? tokens.bone : tokens.rosewood
                        implicitWidth: 16
                        implicitHeight: 16
                    }

                    JammerStateGlyph {
                        anchors.verticalCenter: parent.verticalCenter
                        visible: segment.isSelected
                        kind: "tick"
                        ink: tokens.bone
                        implicitWidth: 12
                        implicitHeight: 12
                    }

                    StyledTextLabel {
                        anchors.verticalCenter: parent.verticalCenter
                        text: segment.modelData.label
                        font: ui.theme.bodyBoldFont
                        color: segment.isSelected ? tokens.bone : tokens.rosewood
                    }
                }
            }
        }
    }
}
