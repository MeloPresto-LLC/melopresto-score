// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

import QtQuick

// Brand tokens for the MeloPresto Jammer link pill and connection popover.
// Deliberately independent of ui.theme / light-dark mode: the pill always
// has a Bone fill, and status inks are used only for borders and glyphs on
// that fill, never as text.
QtObject {
    readonly property color rosewood: "#4A2220"
    readonly property color brass: "#C9A44C"
    readonly property color brassDark: "#A8813A"
    readonly property color bone: "#F6EFE2"
    readonly property color actionInk: "#8F3410"
    readonly property color blockedInk: "#8E2430"
    readonly property color muted: "#6E665E"
}
