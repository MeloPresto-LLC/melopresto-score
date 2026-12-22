// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Muse.Ui
import Muse.UiComponents

// The "MeloPresto Jammer link" connection popover body: USB | Wi-Fi
// segmented control, one-sentence diagnostic with at most one fix button
// plus an optional Check again, the connected summary, and the cable-drop
// block with Retry USB / Switch to Wi-Fi. No modal dialog, no focus steal:
// this is plain popover content.
ColumnLayout {
    id: root

    required property JammerLinkModel model
    property NavigationPanel navigationPanel: null

    property string setupNoteText: ""

    width: 360
    spacing: 14

    JammerLinkTokens { id: tokens }

    function stateIs(name) { return root.model.stateName === name }

    StyledTextLabel {
        Layout.fillWidth: true
        text: qsTrc("notation", "MeloPresto™ Jammer link")
        font: ui.theme.bodyBoldFont
    }

    Rectangle {
        Layout.fillWidth: true
        height: 1
        color: ui.theme.strokeColor
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6

        StyledTextLabel {
            text: qsTrc("notation", "Receive from")
            font: ui.theme.bodyBoldFont
            horizontalAlignment: Text.AlignLeft
        }

        JammerUsbWifiSegmentedControl {
            Layout.fillWidth: true
            selectedTransport: root.model.selectedTransport
            navigationPanel: root.navigationPanel

            onTransportSelected: function(transport) {
                root.setupNoteText = ""
                if (transport === "USB") {
                    root.model.selectUsb()
                } else {
                    root.model.selectWifi()
                }
            }
        }
    }

    // Disconnected: short hint, plus an inline diagnostic banner when a
    // Wi-Fi staff confirmation failed or a transport drop carried a reason.
    ColumnLayout {
        Layout.fillWidth: true
        visible: root.stateIs("Disconnected")
        spacing: 8

        StyledTextLabel {
            Layout.fillWidth: true
            visible: !Boolean(root.model.diagnosticMessage)
            text: qsTrc("notation", "Choose USB or Wi-Fi to receive notes from MeloPresto™ Jammer.")
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignLeft
        }

        Rectangle {
            Layout.fillWidth: true
            visible: Boolean(root.model.diagnosticMessage)
            implicitHeight: disconnectedDiagnosticColumn.implicitHeight + 20
            radius: 4
            color: tokens.bone
            border.width: 1
            border.color: tokens.actionInk

            ColumnLayout {
                id: disconnectedDiagnosticColumn
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    JammerStateGlyph {
                        kind: "triangle"
                        ink: tokens.actionInk
                        implicitWidth: 16
                        implicitHeight: 16
                        Layout.alignment: Qt.AlignTop
                    }

                    StyledTextLabel {
                        Layout.fillWidth: true
                        text: root.model.diagnosticMessage
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignLeft
                        color: tokens.rosewood
                    }
                }

                FlatButton {
                    text: qsTrc("notation", "Check again")
                    visible: root.model.canCheckAgain
                    onClicked: root.model.checkAgain()
                }
            }
        }
    }

    // USB_CableDetected_ActionRequired: one-sentence diagnostic naming the
    // exact OS/driver/component, at most one fix button plus Check again.
    ColumnLayout {
        Layout.fillWidth: true
        visible: root.stateIs("USB_CableDetected_ActionRequired")
        spacing: 8

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: diagnosticColumn.implicitHeight + 20
            radius: 4
            color: tokens.bone
            border.width: 1
            border.color: tokens.actionInk

            ColumnLayout {
                id: diagnosticColumn
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    JammerStateGlyph {
                        kind: "triangle"
                        ink: tokens.actionInk
                        implicitWidth: 16
                        implicitHeight: 16
                        Layout.alignment: Qt.AlignTop
                    }

                    StyledTextLabel {
                        Layout.fillWidth: true
                        text: root.model.diagnosticMessage
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignLeft
                        color: tokens.rosewood
                    }
                }

                RowLayout {
                    spacing: 8

                    FlatButton {
                        text: root.model.remediationButtonText
                        visible: Boolean(text) && root.model.remediationKind !== "CheckAgain"
                        accentButton: true
                        onClicked: root.setupNoteText = root.model.applyRemediation()
                    }

                    FlatButton {
                        text: qsTrc("notation", "Check again")
                        visible: root.model.canCheckAgain
                        onClicked: root.model.checkAgain()
                    }
                }

                StyledTextLabel {
                    Layout.fillWidth: true
                    visible: Boolean(root.setupNoteText)
                    text: root.setupNoteText
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignLeft
                    opacity: 0.85
                }
            }
        }

        StyledTextLabel {
            Layout.fillWidth: true
            visible: root.model.canCheckAgain
            text: qsTrc("notation", "Score re-checks automatically when it regains focus and when the device re-enumerates.")
            opacity: 0.7
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignLeft
        }

        RowLayout {
            Layout.fillWidth: true

            StyledTextLabel {
                Layout.fillWidth: true
                text: qsTrc("notation", "%1 → %2").arg(root.model.phoneKind).arg(root.model.diagnosticOs)
                opacity: 0.7
                horizontalAlignment: Text.AlignLeft
            }

            FlatButton {
                text: qsTrc("notation", "Switch to Wi-Fi")
                visible: root.model.canSwitchToWifi
                onClicked: root.model.switchToWifi()
            }
        }
    }

    // USB_Connected / WiFi_Connected: honest connected summary (never shown
    // on cable presence or an unconfirmed MIDI-CI packet alone; this state is
    // only reached after a verified MIDI-CI exchange and staff confirmation).
    // Wi-Fi also offers Use USB without forcing a switch.
    ColumnLayout {
        Layout.fillWidth: true
        visible: root.stateIs("USB_Connected") || root.stateIs("WiFi_Connected")
        spacing: 8

        StyledTextLabel {
            Layout.fillWidth: true
            text: root.stateIs("USB_Connected")
                  ? qsTrc("notation", "Connected to MeloPresto™ Jammer over USB.")
                  : qsTrc("notation", "Connected to MeloPresto™ Jammer over Wi-Fi.")
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignLeft
        }

        Rectangle {
            Layout.fillWidth: true
            visible: root.model.usbOffer
            implicitHeight: offerRow.implicitHeight + 16
            radius: 4
            color: tokens.bone
            border.width: 1
            border.color: tokens.rosewood

            RowLayout {
                id: offerRow
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                StyledTextLabel {
                    Layout.fillWidth: true
                    text: qsTrc("notation", "USB cable detected.")
                    horizontalAlignment: Text.AlignLeft
                }

                FlatButton {
                    text: qsTrc("notation", "Use USB")
                    visible: root.model.canUseUsb
                    onClicked: root.model.useUsb()
                }
            }
        }

        FlatButton {
            Layout.alignment: Qt.AlignLeft
            text: qsTrc("notation", "Disconnect")
            visible: root.model.canDisconnect
            onClicked: root.model.disconnectLink()
        }
    }

    // Transport_Mismatch_Blocked: explicit, persistent cable-drop block.
    // Zero silent fallback: never an automatic switch to Wi-Fi.
    ColumnLayout {
        Layout.fillWidth: true
        visible: root.stateIs("Transport_Mismatch_Blocked")
        spacing: 8

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: blockedColumn.implicitHeight + 20
            radius: 4
            color: tokens.bone
            border.width: 2
            border.color: tokens.blockedInk

            ColumnLayout {
                id: blockedColumn
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    JammerStateGlyph {
                        kind: "cross"
                        ink: tokens.blockedInk
                        implicitWidth: 16
                        implicitHeight: 16
                        Layout.alignment: Qt.AlignTop
                    }

                    StyledTextLabel {
                        Layout.fillWidth: true
                        text: qsTrc("notation",
                                    "USB disconnected. MeloPresto™ Jammer's notes are not reaching Score, and Score will not switch to Wi-Fi on its own.")
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignLeft
                        color: tokens.rosewood
                    }
                }

                RowLayout {
                    spacing: 8

                    FlatButton {
                        text: qsTrc("notation", "Retry USB")
                        visible: root.model.canRetryUsb
                        accentButton: true
                        onClicked: root.model.retryUsb()
                    }

                    FlatButton {
                        text: qsTrc("notation", "Switch to Wi-Fi")
                        visible: root.model.canSwitchToWifi
                        onClicked: root.model.switchToWifi()
                    }
                }
            }
        }

        StyledTextLabel {
            Layout.fillWidth: true
            text: qsTrc("notation", "Stays until the cable returns or you choose. No toast, no auto-dismiss.")
            opacity: 0.7
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignLeft
        }
    }

    // Screen-reader live region: announces the state politely without
    // moving focus.
    AccessibleItem {
        id: liveRegion
        visualItem: root
        role: MUAccessible.StaticText
        name: qsTrc("notation", "MeloPresto™ Jammer link: %1").arg(
            Boolean(root.model.diagnosticMessage) ? root.model.diagnosticMessage : root.model.stateName)
    }
}
