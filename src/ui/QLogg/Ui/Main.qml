// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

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
    readonly property int shortcutsRevision: PreferencesController.shortcutsRevision
    readonly property bool shortcutsSuspended: {
        const prefs = screenLoader.item as PreferencesSettingsScreen;
        return prefs !== null && prefs.recordingShortcut;
    }

    function resolvedSequences(actionId, revision) {
        if (revision < 0) {
            return [];
        }
        const seq = PreferencesController.shortcutForAction(actionId);
        return seq.length > 0 ? [seq] : [];
    }

    Component.onCompleted: {
        DesignTokens.isDark = PreferencesController.isDarkTheme;
    }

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

    Connections {
        target: PreferencesController

        function onThemeChanged() {
            if (DesignTokens.isDark !== PreferencesController.isDarkTheme) {
                DesignTokens.isDark = PreferencesController.isDarkTheme;
            }
        }
    }

    Connections {
        target: DesignTokens

        function onIsDarkChanged() {
            const expectedTheme = DesignTokens.isDark ? "dark" : "light";
            if (PreferencesController.theme !== expectedTheme) {
                PreferencesController.theme = expectedTheme;
            }
        }
    }

    // Customizable keyboard shortcuts (Items #73 & #79)
    Shortcut {
        sequences: window.resolvedSequences("open", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended
        onActivated: {
            ApplicationController.setActiveScreen(0);
            const viewer = screenLoader.item as MainLogViewerScreen;
            if (viewer) {
                viewer.openFileDialog();
            }
        }
    }

    Shortcut {
        sequences: window.resolvedSequences("closeTab", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && ApplicationController.activeTabIndex >= 0
        onActivated: ApplicationController.closeTab(ApplicationController.activeTabIndex)
    }

    Shortcut {
        sequences: window.resolvedSequences("nextTab", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && ApplicationController.tabCount > 1
        onActivated: ApplicationController.nextTab()
    }

    Shortcut {
        sequences: window.resolvedSequences("search", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
        onActivated: {
            ApplicationController.setActiveScreen(0);
            const viewer = screenLoader.item as MainLogViewerScreen;
            if (viewer) {
                viewer.focusSearch();
            }
        }
    }

    Shortcut {
        sequences: window.resolvedSequences("nextMatch", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
        onActivated: window.activeTab.search.nextMatch()
    }

    Shortcut {
        sequences: window.resolvedSequences("prevMatch", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
        onActivated: window.activeTab.search.prevMatch()
    }

    Shortcut {
        sequences: window.resolvedSequences("jumpToLine", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
        onActivated: jumpDialog.open()
    }

    Shortcut {
        sequences: window.resolvedSequences("toggleBookmark", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
        onActivated: window.activeTab.toggleBookmark(window.activeTab.cursorLine)
    }

    Shortcut {
        sequences: window.resolvedSequences("nextBookmark", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
        onActivated: window.activeTab.nextBookmark()
    }

    Shortcut {
        sequences: window.resolvedSequences("prevBookmark", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
        onActivated: window.activeTab.prevBookmark()
    }

    Shortcut {
        sequences: window.resolvedSequences("sendToScratchpad", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
        onActivated: {
            const viewer = screenLoader.item as MainLogViewerScreen;
            if (viewer) {
                viewer.sendCurrentToScratchpad();
            }
        }
    }

    Shortcut {
        sequences: window.resolvedSequences("preferences", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended
        onActivated: ApplicationController.setActiveScreen(4)
    }

    Shortcut {
        sequences: window.resolvedSequences("quit", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended
        onActivated: Qt.quit()
    }

    Shortcut {
        sequences: window.resolvedSequences("toggleFollowTail", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended && window.activeTab !== null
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
                        return preferencesComponent;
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
        id: preferencesComponent

        PreferencesSettingsScreen {}
    }
}
