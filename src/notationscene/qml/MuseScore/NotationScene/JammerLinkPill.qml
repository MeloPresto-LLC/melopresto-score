// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

pragma ComponentBehavior: Bound

import QtQuick

import Muse.Ui
import Muse.UiComponents

import "internal/jammerlink"

// Compact 24 px Jammer status pill in the top toolbar:
// single leading icon (canonical Jammer note-button silhouette or warning
// triangle) + concise label. Every state differs by shape + slash + label
// (never colour alone). Clicking opens the "MeloPresto Jammer link"
// connection popover; Tools > MeloPresto Jammer link opens the same popover.
FlatButton {
    id: root

    JammerLinkModel {
        id: linkModel
        Component.onCompleted: linkModel.load()
        onPopoverOpenRequested: popup.open()
    }

    JammerLinkTokens { id: tokens }

    readonly property bool isDarkTheme: Boolean(ui.theme.isDark)

    readonly property var visuals: {
        switch (linkModel.stateName) {
        case "USB_Connected":
            return {
                label: qsTrc("notation", "Jammer · USB"),
                iconMode: "solid",
                borderStyle: "connected",
                isIdle: false
            }
        case "WiFi_Connected":
            return {
                label: qsTrc("notation", "Jammer · Wi-Fi"),
                iconMode: "solid",
                borderStyle: "connected",
                isIdle: false
            }
        case "USB_CableDetected_ActionRequired":
            if (linkModel.diagnosticCode === "transport.staff-confirmation-required") {
                return {
                    label: qsTrc("notation", "Jammer · Check"),
                    iconMode: "warning",
                    borderStyle: "action",
                    isIdle: false
                }
            }
            if (linkModel.connecting) {
                return {
                    label: qsTrc("notation", "Jammer · Waiting"),
                    iconMode: "hollowSlashed",
                    borderStyle: "action",
                    isIdle: false
                }
            }
            return {
                label: qsTrc("notation", "Jammer · Fix USB"),
                iconMode: "warning",
                borderStyle: "action",
                isIdle: false
            }
        case "Transport_Mismatch_Blocked":
            return {
                label: qsTrc("notation", "Jammer · USB lost"),
                iconMode: "hollowSlashed",
                borderStyle: "faultDashed",
                isIdle: false
            }
        default:
            if (linkModel.diagnosticCode === "transport.staff-confirmation-required") {
                return {
                    label: qsTrc("notation", "Jammer · Check"),
                    iconMode: "warning",
                    borderStyle: "action",
                    isIdle: false
                }
            }
            if (linkModel.connecting && linkModel.selectedTransport !== "None") {
                return {
                    label: qsTrc("notation", "Jammer · Waiting"),
                    iconMode: "hollowSlashed",
                    borderStyle: "action",
                    isIdle: false
                }
            }
            return {
                label: qsTrc("notation", "Jammer off"),
                iconMode: "hollowSlashed",
                borderStyle: "none",
                isIdle: true
            }
        }
    }

    readonly property string pillText: visuals.label

    readonly property color leadingIconColor: {
        switch (visuals.borderStyle) {
        case "connected":
            return isDarkTheme ? tokens.connectedIconDark : tokens.connectedIconLight
        case "action":
            return isDarkTheme ? tokens.actionInkDark : tokens.actionInkLight
        case "faultDashed":
            return isDarkTheme ? tokens.faultInkDark : tokens.faultInkLight
        default:
            return isDarkTheme ? tokens.idleIconDark : tokens.idleIconLight
        }
    }

    readonly property color labelTextColor: {
        if (visuals.isIdle) {
            return isDarkTheme ? tokens.idleTextDark : tokens.idleTextLight
        }
        return isDarkTheme ? tokens.pillTextDark : tokens.rosewood
    }

    text: ""
    transparent: true
    isNarrow: true
    margins: 8
    implicitHeight: 24

    toolTipTitle: visuals.isIdle
                  ? qsTrc("notation", "Jammer not connected — click to connect")
                  : pillText
    toolTipDescription: visuals.isIdle
                        ? ""
                        : qsTrc("notation", "Open the MeloPresto™ Jammer link connection popover.")

    accessible.name: pillText

    onClicked: popup.toggleOpened()

    backgroundItem: Component {
        Item {
            anchors.fill: parent

            // Idle hover/press surface: standard Score toolbar button fill.
            Rectangle {
                id: idleHoverFill
                anchors.fill: parent
                radius: 12
                visible: root.visuals.isIdle && (root.mouseArea.containsMouse || root.mouseArea.pressed)
                color: ui.theme.buttonColor
                opacity: root.mouseArea.pressed ? ui.theme.buttonOpacityHit : ui.theme.buttonOpacityHover
            }

            // Active / alert pill capsule fill and solid border.
            Rectangle {
                id: capsule
                anchors.fill: parent
                radius: 12
                visible: !root.visuals.isIdle
                color: root.isDarkTheme ? tokens.pillFillDark : tokens.bone
                border.width: {
                    switch (root.visuals.borderStyle) {
                    case "connected": return 1
                    case "action": return 1.5
                    default: return 0
                    }
                }
                border.color: {
                    switch (root.visuals.borderStyle) {
                    case "connected":
                        return root.isDarkTheme ? tokens.pillConnectedBorderDark : tokens.rosewood
                    case "action":
                        return root.isDarkTheme ? tokens.actionInkDark : tokens.actionInkLight
                    default:
                        return "transparent"
                    }
                }
            }

            // Subtle hover/press feedback on active/alert pills.
            Rectangle {
                anchors.fill: parent
                radius: 12
                visible: !root.visuals.isIdle && (root.mouseArea.containsMouse || root.mouseArea.pressed)
                color: root.isDarkTheme ? "#FFFFFF" : "#000000"
                opacity: root.mouseArea.pressed ? 0.10 : 0.05
            }

            // 1.5 px dashed crimson border reserved exclusively for the
            // broken/blocked cable-dropped fault state.
            Canvas {
                id: dashedBorder
                anchors.fill: parent
                visible: root.visuals.borderStyle === "faultDashed"
                antialiasing: true

                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                onVisibleChanged: if (visible) requestPaint()

                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    if (width <= 0 || height <= 0) {
                        return
                    }
                    ctx.lineWidth = 1.5
                    ctx.strokeStyle = root.isDarkTheme ? tokens.faultInkDark : tokens.faultInkLight
                    ctx.setLineDash([4, 3])
                    var r = Math.min(12, height / 2)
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
                    function onIsDarkThemeChanged() { dashedBorder.requestPaint() }
                }
            }

            NavigationFocusBorder {
                navigationCtrl: root.navigation
                drawOutsideParent: false
            }
        }
    }

    contentItem: Component {
        Row {
            id: pillContent
            objectName: "jammerPillContentRow"
            spacing: 5

            JammerPillIcon {
                objectName: "jammerPillLeadingIcon"
                anchors.verticalCenter: parent.verticalCenter
                mode: root.visuals.iconMode
                ink: root.leadingIconColor
                strokeWidth: 1.5
                dark: root.isDarkTheme
                fault: root.visuals.borderStyle === "faultDashed"
            }

            StyledTextLabel {
                objectName: "jammerPillLabel"
                anchors.verticalCenter: parent.verticalCenter
                text: root.pillText
                color: root.labelTextColor
                font {
                    family: ui.theme.bodyFont.family
                    pixelSize: 12
                    weight: Font.Medium
                    letterSpacing: -0.3
                }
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
