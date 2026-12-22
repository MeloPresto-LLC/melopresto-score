// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

import QtQuick

// Brand and status tokens for the MeloPresto Jammer link pill and connection
// popover, with light and dark theme pairs for the compact status pill.
QtObject {
    readonly property color rosewood: "#4A2220"
    readonly property color brass: "#C9A44C"
    readonly property color brassDark: "#A8813A"
    readonly property color bone: "#F6EFE2"

    // Popover & pill status inks (light theme defaults).
    readonly property color actionInk: "#8F4A00"
    readonly property color blockedInk: "#B3262E"
    readonly property color muted: "#6B6560"

    // Compact pill light / dark theme pairs.
    readonly property color idleIconLight: "#6B6560"
    readonly property color idleIconDark: "#9E9891"
    // Muted toolbar label text with >= 4.5:1 contrast on light (#E6E9ED / #F5F5F6)
    // and dark (#363638 / #2D2D30) toolbar surfaces.
    readonly property color idleTextLight: "#5C5752"
    readonly property color idleTextDark: "#B5AFA8"

    readonly property color connectedIconLight: "#1F6F43"
    readonly property color connectedIconDark: "#3FA66B"

    readonly property color actionInkLight: "#8F4A00"
    readonly property color actionInkDark: "#E09638"

    readonly property color faultInkLight: "#B3262E"
    readonly property color faultInkDark: "#E05259"

    // Subtle warm tint for active/alert pill fills on dark theme, paired with
    // legible Bone label text and warm Rosewood-tinted border.
    readonly property color pillFillDark: "#3A332D"
    readonly property color pillConnectedBorderDark: "#9C726B"
    readonly property color pillTextDark: "#F6EFE2"
}
