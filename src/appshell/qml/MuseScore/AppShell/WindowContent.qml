/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2021 MuseScore Limited and others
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

pragma ComponentBehavior: Bound

import QtQuick

import Muse.Ui
import Muse.UiComponents
import Muse.Dock
import MuseScore.AppShell
import MuseScore.NotationScene

import "./HomePage"
import "./NotationPage"
import "./NotationReviewPage"
import "./PublishPage"
import "./DevTools"

DockWindow {
    id: root

    objectName: "WindowContent"

    onPageLoaded: {
        interactiveProvider.onPageOpened()
        window.opacity = 1.0
    }

    InteractiveProvider {
        id: interactiveProvider
        topParent: root

        onRequestedDockPage: function(uri, params) {
            root.loadPage(uri, params)
        }
    }

    NavigationSection {
        id: topToolbarKeyNavSec
        name: "TopTool"
        order: 1
    }

    toolBars: [
        DockToolBar {
            id: mainToolBar

            objectName: "mainToolBar"
            title: qsTrc("appshell", "Main toolbar")

            floatable: false
            closable: false

            navigationSection: topToolbarKeyNavSec

            MainToolBar {
                id: toolBar
                navigation.section: mainToolBar.navigationSection
                navigation.order: 1

                currentUri: root.currentPageUri

                navigation.onActiveChanged: {
                    if (navigation.active) {
                        mainToolBar.forceActiveFocus()
                    }
                }

                onSelected: function(uri) {
                    api.launcher.open(uri)
                }

                Component.onCompleted: {
                    toolBar.focusOnFirst()
                }
            }
        },

        // The MeloPresto™ Jammer link transport pill is pinned to the right
        // end of this top tab bar: chosen over the bottom status bar because
        // the top bar is in the user's primary scanning path. A dedicated
        // right-aligned DockToolBar is required: DockWindow::alignTopLevelToolBars
        // only pushes toolbars to the window edge when distinct Left/Right
        // (and, for pages that have one, Center) toolbars exist to stretch
        // between.
        DockToolBar {
            id: jammerLinkToolBar

            objectName: "jammerLinkToolBar"
            title: qsTrc("appshell", "MeloPresto Jammer link")

            floatable: false
            closable: false
            resizable: false
            separatorsVisible: false

            alignment: DockToolBarAlignment.Right

            navigationSection: topToolbarKeyNavSec

            Item {
                id: jammerLinkToolBarContent

                implicitWidth: jammerLinkPill.implicitWidth
                implicitHeight: jammerLinkPill.implicitHeight

                NavigationPanel {
                    id: jammerLinkNavPanel
                    name: "JammerLinkToolBar"
                    section: jammerLinkToolBar.navigationSection
                    order: 2
                    enabled: jammerLinkToolBar.visible
                    accessible.name: qsTrc("appshell", "MeloPresto Jammer link") + " " + jammerLinkNavPanel.directionInfo
                }

                JammerLinkPill {
                    id: jammerLinkPill

                    anchors.verticalCenter: parent.verticalCenter

                    navigation.panel: jammerLinkNavPanel
                    navigation.order: 1
                }
            }
        }
    ]

    pages: [
        HomePage {
            window: root.window
        },

        NotationPage {
            topToolbarKeyNavSec: topToolbarKeyNavSec
        },

        NotationReviewPage {
            topToolbarKeyNavSec: topToolbarKeyNavSec
        },

        PublishPage {
            topToolbarKeyNavSec: topToolbarKeyNavSec
        },

        DevToolsPage {}
    ]
}
