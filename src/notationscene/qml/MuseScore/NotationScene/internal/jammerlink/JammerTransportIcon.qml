// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

import QtQuick

// The transport icon half of the pill/popover anatomy: "usb" (USB trident),
// "wifi" (Wi-Fi fan), or "broken-link" (Disconnected, no transport
// selected). MuseScore's icon font has no USB or Wi-Fi glyph, so these are
// drawn directly rather than invented as new IconCode entries.
Canvas {
    id: root

    property string kind: "usb" // "usb" | "wifi" | "broken-link"
    property color ink: "#4A2220"
    property real strokeWidth: 1.3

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

        if (root.kind === "usb") {
            // Simplified USB trident: a stem from the plug up to a crossbar,
            // then three branches ending in circle / square / triangle.
            var stemX = w * 0.32
            var topY = h * 0.18
            var midY = h * 0.52
            var botY = h * 0.92

            ctx.beginPath()
            ctx.moveTo(stemX, botY)
            ctx.lineTo(stemX, topY)
            ctx.stroke()

            ctx.beginPath()
            ctx.moveTo(stemX, midY)
            ctx.lineTo(w * 0.72, midY)
            ctx.stroke()
            ctx.beginPath()
            ctx.moveTo(w * 0.72, midY)
            ctx.lineTo(w * 0.72, h * 0.3)
            ctx.stroke()

            // Plug body at the bottom of the stem.
            ctx.fillRect(stemX - w * 0.12, botY - h * 0.02, w * 0.24, h * 0.1)

            // Circle terminal (top of stem).
            ctx.beginPath()
            ctx.arc(stemX, topY - h * 0.02, w * 0.1, 0, 2 * Math.PI)
            ctx.stroke()

            // Square terminal (branch end).
            ctx.strokeRect(w * 0.72 - w * 0.08, h * 0.3 - w * 0.08, w * 0.16, w * 0.16)

        } else if (root.kind === "wifi") {
            var cx = w / 2
            var baseY = h * 0.86
            ctx.beginPath()
            ctx.arc(cx, baseY, Math.max(root.strokeWidth * 0.7, 1.0), 0, 2 * Math.PI)
            ctx.fill()

            var radii = [h * 0.22, h * 0.42, h * 0.62]
            for (var i = 0; i < radii.length; ++i) {
                ctx.beginPath()
                ctx.arc(cx, baseY, radii[i], Math.PI * 1.22, Math.PI * 1.78)
                ctx.stroke()
            }
        } else if (root.kind === "broken-link") {
            // Two chain links with a visible gap between them.
            ctx.save()
            ctx.translate(w * 0.32, h * 0.68)
            ctx.rotate(-Math.PI / 4)
            ctx.strokeRect(-w * 0.17, -h * 0.11, w * 0.34, h * 0.22)
            ctx.restore()

            ctx.save()
            ctx.translate(w * 0.68, h * 0.32)
            ctx.rotate(-Math.PI / 4)
            ctx.strokeRect(-w * 0.17, -h * 0.11, w * 0.34, h * 0.22)
            ctx.restore()
        }
    }
}
