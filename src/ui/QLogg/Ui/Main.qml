// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QLogg.App

ApplicationWindow {
    id: window

    visible: true
    width: 1280
    height: 840
    minimumWidth: 960
    minimumHeight: 640
    title: qsTr("QLogg")
    color: DesignTokens.surface

    readonly property LogTabController activeTab: ApplicationController.activeTab

    // Window drop target for drag-and-drop log file opening
    DropArea {
        anchors.fill: parent
        onDropped: function (drop) {
            if (drop.hasUrls) {
                ApplicationController.openFiles(drop.urls);
            }
        }
    }

    Connections {
        target: ApplicationController

        function onRaiseWindowRequested(activationToken) {
            window.show();
            window.raise();
            window.requestActivate();
        }
    }

    // Default keyboard shortcuts (Item #79)
    Shortcut {
        sequences: [StandardKey.Open]
        onActivated: {
            ApplicationController.setActiveScreen(0);
            const viewer = screenLoader.item as MainLogViewerScreen;
            if (viewer) {
                viewer.openFileDialog();
            }
        }
    }

    Shortcut {
        sequences: ["Ctrl+W"]
        enabled: ApplicationController.activeTabIndex >= 0
        onActivated: ApplicationController.closeTab(ApplicationController.activeTabIndex)
    }

    Shortcut {
        sequences: ["Ctrl+Tab"]
        enabled: ApplicationController.tabCount > 1
        onActivated: ApplicationController.nextTab()
    }

    Shortcut {
        sequences: [StandardKey.Find]
        enabled: window.activeTab !== null
        onActivated: {
            ApplicationController.setActiveScreen(0);
            const viewer = screenLoader.item as MainLogViewerScreen;
            if (viewer) {
                viewer.focusSearch();
            }
        }
    }

    Shortcut {
        sequences: ["F3"]
        enabled: window.activeTab !== null
        onActivated: window.activeTab.search.nextMatch()
    }

    Shortcut {
        sequences: ["Shift+F3"]
        enabled: window.activeTab !== null
        onActivated: window.activeTab.search.prevMatch()
    }

    Shortcut {
        sequences: ["Ctrl+G"]
        enabled: window.activeTab !== null
        onActivated: jumpDialog.open()
    }

    Shortcut {
        sequences: ["Ctrl+B"]
        enabled: window.activeTab !== null
        onActivated: window.activeTab.toggleBookmark(window.activeTab.cursorLine)
    }

    Shortcut {
        sequences: ["F2"]
        enabled: window.activeTab !== null
        onActivated: window.activeTab.nextBookmark()
    }

    Shortcut {
        sequences: ["Shift+F2"]
        enabled: window.activeTab !== null
        onActivated: window.activeTab.prevBookmark()
    }

    Shortcut {
        sequences: ["Ctrl+Shift+D"]
        enabled: window.activeTab !== null
        onActivated: {
            const viewer = screenLoader.item as MainLogViewerScreen;
            if (viewer) {
                viewer.sendCurrentToScratchpad();
            }
        }
    }

    Shortcut {
        sequences: ["Ctrl+,"]
        onActivated: ApplicationController.setActiveScreen(4)
    }

    Shortcut {
        sequences: ["Ctrl+Q"]
        onActivated: Qt.quit()
    }

    Shortcut {
        sequences: ["Ctrl+Shift+T"]
        enabled: window.activeTab !== null
        onActivated: window.activeTab.followTail = !window.activeTab.followTail
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            NavigationRail {
                Layout.fillHeight: true
                activeScreen: ApplicationController.activeScreen
                liveActive: window.activeTab !== null && window.activeTab.followTail
                onScreenSelected: function (idx) {
                    ApplicationController.setActiveScreen(idx);
                }
            }

            Loader {
                id: screenLoader

                Layout.fillWidth: true
                Layout.fillHeight: true
                asynchronous: false
                sourceComponent: {
                    switch (ApplicationController.activeScreen) {
                    case 0:
                        return mainViewerComponent;
                    case 1:
                        return highlightersPlaceholder;
                    case 2:
                        return scratchpadPlaceholder;
                    case 3:
                        return filtersPlaceholder;
                    case 4:
                        return settingsPlaceholder;
                    default:
                        return mainViewerComponent;
                    }
                }
            }
        }

        StatusBar {
            Layout.fillWidth: true
            fileSummary: window.activeTab ? (window.activeTab.filePath + " (" + window.activeTab.fileSizeText + ")") : qsTr("No file open")
            lineCountText: window.activeTab ? qsTr("%1 lines").arg(window.activeTab.totalLines) : qsTr("0 lines")
            cursorText: window.activeTab ? qsTr("Ln %1, Col %2").arg(window.activeTab.cursorLine + 1).arg(window.activeTab.leftColumn + 1) : qsTr("Ln 1, Col 1")
            encodingText: window.activeTab ? window.activeTab.encodingName : "UTF-8"
            engineBadgeText: window.activeTab ? window.activeTab.search.engineBadgeText : qsTr("PCRE2-JIT")
            engineFallbackActive: window.activeTab ? window.activeTab.search.isFallbackActive : false
            warningText: window.activeTab ? window.activeTab.warningStatusText : ""
            tailCacheText: window.activeTab ? window.activeTab.tailCacheStatusText : ""
            followTail: window.activeTab ? window.activeTab.followTail : false
            onEncodingSelected: function (enc) {
                if (window.activeTab) {
                    window.activeTab.setEncodingOverride(enc);
                }
            }
        }
    }

    JumpToLineDialog {
        id: jumpDialog

        maxLineNumber: window.activeTab ? Math.max(1, window.activeTab.totalLines) : 1
        onJumpRequested: function (oneBasedLine) {
            if (window.activeTab) {
                window.activeTab.jumpToLine(oneBasedLine);
            }
        }
    }

    Component {
        id: mainViewerComponent

        MainLogViewerScreen {}
    }

    Component {
        id: highlightersPlaceholder

        PlaceholderScreen {
            screenTitle: qsTr("Highlighters Configuration")
            screenDescription: qsTr("Ordered regex and substring highlighting rules with live preview and JSON import/export.")
            targetPhase: qsTr("Planned for Phase 3")
        }
    }

    Component {
        id: scratchpadPlaceholder

        PlaceholderScreen {
            screenTitle: qsTr("Scratchpad & Payload Decoder")
            screenDescription: qsTr("Chained off-thread decoders for Base64, URL, Hex, JWT, JSON, XML, HTML entities, Unix timestamps, and gzip/zlib.")
            targetPhase: qsTr("Planned for Phase 3")
        }
    }

    Component {
        id: filtersPlaceholder

        PlaceholderScreen {
            screenTitle: qsTr("Predefined Filters & Archives")
            screenDescription: qsTr("Reusable incident regex cards, pinned favorites, and staged compressed archive cache management.")
            targetPhase: qsTr("Planned for Phase 3")
        }
    }

    Component {
        id: settingsPlaceholder

        PlaceholderScreen {
            screenTitle: qsTr("Preferences & Encoding Settings")
            screenDescription: qsTr("Engine cache budgets, Vectorscan toggle, typography, encoding defaults, shortcuts, licenses, and diagnostics.")
            targetPhase: qsTr("Planned for Phase 2")
        }
    }
}
