// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

import QtQuick
import QtQuick.Shapes

// Leading vector icon for the compact 24 px Jammer status pill:
// - "hollowSlashed": upright canonical Jammer note-button outline
//   (1.5 px stroke, transparent interior) with a 45-degree diagonal slash
//   from top-left to bottom-right (idle and cable-dropped fault states).
// - "solid": solid filled upright canonical Jammer note-button silhouette,
//   no slash (USB / Wi-Fi connected states).
// - "warning": warning triangle outline (14-15 px, 1.5 px stroke) with
//   exclamation mark (action-required state).
//
// The note-button is drawn by Qt's SVG image renderer straight from bundled
// copies of the canonical SVG (same path and viewBox geometry as the
// canonical asset), pre-coloured for each state and theme, so the silhouette
// is exactly the canonical geometry and upright.
Item {
    id: root

    property string mode: "hollowSlashed" // "hollowSlashed" | "solid" | "warning"
    property color ink: "#6B6560"
    property real strokeWidth: 1.5
    property bool dark: false
    property bool fault: false

    // 16 px tall note-button; warning triangle uses 14 x 15.
    implicitHeight: mode === "warning" ? 15 : 16
    // Outline variants use a viewBox expanded for the stroke (680 x 794.56);
    // the filled variants keep the canonical viewBox (596 x 710.56).
    implicitWidth: {
        if (mode === "warning") {
            return 14
        }
        if (mode === "solid") {
            return Math.round(16 * 596.0 / 710.56 * 100) / 100
        }
        return Math.round(16 * 680.0 / 794.56 * 100) / 100
    }

    readonly property real renderScale: 8

    readonly property string noteButtonSource: {
        var theme = root.dark ? "dark" : "light"
        if (root.mode === "solid") {
            return "jammer-button-canonical-filled-connected-" + theme + ".svg"
        }
        if (root.fault) {
            return "jammer-button-canonical-outline-fault-" + theme + ".svg"
        }
        return "jammer-button-canonical-outline-idle-" + theme + ".svg"
    }

    Image {
        id: noteButton
        anchors.fill: parent
        visible: root.mode === "solid" || root.mode === "hollowSlashed"
        source: root.noteButtonSource
        sourceSize.width: Math.round(root.width * root.renderScale)
        sourceSize.height: Math.round(root.height * root.renderScale)
        fillMode: Image.PreserveAspectFit
        smooth: true
        mipmap: true
    }

    // 45-degree diagonal slash (top-left to bottom-right) across the hollow
    // note-button, extending slightly past the outline.
    Rectangle {
        visible: root.mode === "hollowSlashed"
        anchors.centerIn: parent
        width: root.strokeWidth
        height: Math.min(root.width, root.height) * 1.2
        radius: width / 2
        color: root.ink
        rotation: -45
        antialiasing: true
    }

    // Shape path coordinates are relative to the Shape item's top-left, so
    // centre the 14 x 15 warning triangle by offsetting every path point by
    // half the Shape size (7, 7.5).
    Shape {
        id: warningShape
        anchors.centerIn: parent
        width: 14
        height: 15
        visible: root.mode === "warning"
        preferredRendererType: Shape.CurveRenderer
        antialiasing: true

        ShapePath {
            fillColor: "transparent"
            strokeColor: root.ink
            strokeWidth: root.strokeWidth
            joinStyle: ShapePath.RoundJoin
            capStyle: ShapePath.RoundCap

            PathSvg {
                path: "M 7 1.25 L 13 13.75 L 1 13.75 Z"
            }
        }

        ShapePath {
            fillColor: "transparent"
            strokeColor: root.ink
            strokeWidth: root.strokeWidth
            capStyle: ShapePath.RoundCap
            startX: 7
            startY: 5.2

            PathLine {
                x: 7
                y: 8.8
            }
        }

        ShapePath {
            fillColor: root.ink
            strokeColor: "transparent"
            strokeWidth: -1

            PathSvg {
                path: "M 7.9 11.3 A 0.9 0.9 0 1 0 6.1 11.3 A 0.9 0.9 0 1 0 7.9 11.3 Z"
            }
        }
    }
}
