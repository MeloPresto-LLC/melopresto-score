// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

import QtQuick

// One of the four state-glyph shapes from the pill state encoding table
// (see docs/usb-transport-backend.md §2.3): "ring" (open ring,
// Disconnected), "check" (check in circle, *_Connected), "triangle"
// (triangle with !, USB_CableDetected_ActionRequired), or "cross" (circle
// with X, Transport_Mismatch_Blocked). Shape alone carries the state, never
// colour alone.
Canvas {
    id: root

    property string kind: "ring" // "ring" | "check" | "triangle" | "cross" | "tick"
    property color ink: "#4A2220"
    property real strokeWidth: 1.4

    implicitWidth: 14
    implicitHeight: 14

    onKindChanged: requestPaint()
    onInkChanged: requestPaint()
    onPaint: {
        var ctx = getContext("2d")
        ctx.clearRect(0, 0, root.width, root.height)
        ctx.strokeStyle = root.ink
        ctx.fillStyle = root.ink
        ctx.lineWidth = root.strokeWidth
        ctx.lineCap = "round"
        ctx.lineJoin = "round"

        var w = root.width
        var h = root.height
        var cx = w / 2
        var cy = h / 2
        var r = Math.min(w, h) / 2 - root.strokeWidth

        if (root.kind === "ring") {
            ctx.beginPath()
            ctx.arc(cx, cy, r, 0, 2 * Math.PI)
            ctx.stroke()
        } else if (root.kind === "tick") {
            // Bare checkmark, no circle: the segmented control's selection
            // glyph, a check before the label. Drawn rather than an
            // IconCode glyph so it renders identically wherever the brand
            // icon font is unavailable.
            ctx.beginPath()
            ctx.moveTo(cx - r * 0.5, cy + r * 0.05)
            ctx.lineTo(cx - r * 0.1, cy + r * 0.45)
            ctx.lineTo(cx + r * 0.55, cy - r * 0.4)
            ctx.stroke()
        } else if (root.kind === "check") {
            ctx.beginPath()
            ctx.arc(cx, cy, r, 0, 2 * Math.PI)
            ctx.stroke()
            ctx.beginPath()
            ctx.moveTo(cx - r * 0.5, cy + r * 0.05)
            ctx.lineTo(cx - r * 0.1, cy + r * 0.45)
            ctx.lineTo(cx + r * 0.55, cy - r * 0.4)
            ctx.stroke()
        } else if (root.kind === "triangle") {
            var top = { x: cx, y: cy - r }
            var left = { x: cx - r * 0.95, y: cy + r * 0.8 }
            var right = { x: cx + r * 0.95, y: cy + r * 0.8 }
            ctx.beginPath()
            ctx.moveTo(top.x, top.y)
            ctx.lineTo(right.x, right.y)
            ctx.lineTo(left.x, left.y)
            ctx.closePath()
            ctx.stroke()
            // Exclamation mark: stem + dot.
            ctx.beginPath()
            ctx.moveTo(cx, cy - r * 0.25)
            ctx.lineTo(cx, cy + r * 0.2)
            ctx.stroke()
            ctx.beginPath()
            ctx.arc(cx, cy + r * 0.5, Math.max(root.strokeWidth * 0.6, 0.8), 0, 2 * Math.PI)
            ctx.fill()
        } else if (root.kind === "cross") {
            ctx.beginPath()
            ctx.arc(cx, cy, r, 0, 2 * Math.PI)
            ctx.stroke()
            var d = r * 0.5
            ctx.beginPath()
            ctx.moveTo(cx - d, cy - d)
            ctx.lineTo(cx + d, cy + d)
            ctx.moveTo(cx + d, cy - d)
            ctx.lineTo(cx - d, cy + d)
            ctx.stroke()
        }
    }
}
