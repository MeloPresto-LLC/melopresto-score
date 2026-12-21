// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

pragma ComponentBehavior: Bound

import QtQuick

import Muse.Ui
import Muse.UiComponents

import "internal/jammerlink"

// The "Jammer · <state>" transport pill: transport icon + label + state
// glyph + border style, glanceable in half a second, never colour alone.
// One click opens the "MeloPresto Jammer link" connection popover; Tools >
// MeloPresto Jammer link opens the same popover (one connection surface).
// No modal dialog, no focus steal on state change.
FlatButton {
    id: root

    JammerLinkModel {
        id: linkModel
        Component.onCompleted: linkModel.load()
        onPopoverOpenRequested: popup.open()
    }

    JammerLinkTokens { id: tokens }

    readonly property var visuals: {
        switch (linkModel.stateName) {
        case "USB_Connected":
            return { suffix: qsTrc("notation", "USB"), iconKind: "usb", glyphKind: "check", border: "solidRosewood" }
        case "WiFi_Connected":
            return { suffix: qsTrc("notation", "Wi-Fi"), iconKind: "wifi", glyphKind: "check", border: "solidRosewood" }
        case "USB_CableDetected_ActionRequired":
            return { suffix: qsTrc("notation", "USB · Fix needed"), iconKind: "usb", glyphKind: "triangle", border: "solidAction2pt" }
        case "Transport_Mismatch_Blocked":
            return { suffix: qsTrc("notation", "USB disconnected"), iconKind: "usb", glyphKind: "cross", border: "dashedBlocked2pt" }
        default:
            return { suffix: qsTrc("notation", "Not connected"), iconKind: "broken-link", glyphKind: "ring", border: "dashedMuted" }
        }
    }

    readonly property string pillText: qsTrc("notation", "Jammer · %1").arg(visuals.suffix)

    text: ""
    transparent: true
    isNarrow: true
    toolTipTitle: pillText
    toolTipDescription: qsTrc("notation", "Open the MeloPresto™ Jammer link connection popover.")

    accessible.name: pillText

    onClicked: popup.toggleOpened()

    backgroundItem: Component {
        Item {
            anchors.fill: parent

            Rectangle {
                id: capsule
                anchors.fill: parent
                radius: height / 2
                color: tokens.bone
                border.width: root.visuals.border === "solidAction2pt" ? 2 : 1
                border.color: {
                    switch (root.visuals.border) {
                    case "solidRosewood": return tokens.rosewood
                    case "solidAction2pt": return tokens.actionInk
                    default: return "transparent"
                    }
                }
            }

            // Dashed borders (Disconnected, Transport_Mismatch_Blocked) need
            // a Canvas overlay: QML Rectangle borders cannot be dashed.
            Canvas {
                id: dashedBorder
                anchors.fill: parent
                visible: root.visuals.border === "dashedMuted" || root.visuals.border === "dashedBlocked2pt"
                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    var dashed = root.visuals.border === "dashedBlocked2pt"
                    ctx.lineWidth = dashed ? 2 : 1
                    ctx.strokeStyle = dashed ? tokens.blockedInk : tokens.muted
                    ctx.setLineDash([4, 3])
                    var r = height / 2
                    var inset = ctx.lineWidth / 2
                    ctx.beginPath()
                    ctx.moveTo(r, inset)
                    ctx.lineTo(width - r, inset)
                    ctx.arc(width - r, r, r - inset, -Math.PI / 2, Math.PI / 2)
                    ctx.lineTo(r, height - inset)
                    ctx.arc(r, r, r - inset, Math.PI / 2, -Math.PI / 2 + 2 * Math.PI)
                    ctx.closePath()
                    ctx.stroke()
                }
                Component.onCompleted: dashedBorder.requestPaint()
                Connections {
                    target: root
                    function onVisualsChanged() { dashedBorder.requestPaint() }
                }
            }
        }
    }

    contentItem: Component {
        Row {
            id: pillContent
            spacing: 6

            JammerTransportIcon {
                anchors.verticalCenter: parent.verticalCenter
                kind: root.visuals.iconKind
                ink: tokens.rosewood
                implicitWidth: 14
                implicitHeight: 14
            }

            StyledTextLabel {
                anchors.verticalCenter: parent.verticalCenter
                text: root.pillText
                color: tokens.rosewood
                font: ui.theme.bodyFont
            }

            JammerStateGlyph {
                anchors.verticalCenter: parent.verticalCenter
                kind: root.visuals.glyphKind
                ink: {
                    switch (root.visuals.border) {
                    case "solidRosewood": return tokens.rosewood
                    case "solidAction2pt": return tokens.actionInk
                    case "dashedBlocked2pt": return tokens.blockedInk
                    default: return tokens.muted
                    }
                }
                implicitWidth: 12
                implicitHeight: 12
            }
        }
    }

    StyledPopupView {
        id: popup

        anchorItem: ui.rootItem
        contentWidth: popupLoader.width
        contentHeight: popupLoader.height
        placementPolicies: PopupView.PreferBelow | PopupView.PreferRight

        contentData: Loader {
            id: popupLoader
            sourceComponent: JammerLinkPopoverContent {
                model: linkModel
            }
        }
    }
}
