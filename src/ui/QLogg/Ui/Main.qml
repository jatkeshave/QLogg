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

    readonly property string statusContextLeft: {
        switch (ApplicationController.activeScreen) {
        case 1:
            {
                const appliedName = ApplicationController.activeHighlighterName;
                const editName = HighlightersController.activeSetName;
                const appliedText = appliedName.length > 0 ? appliedName : qsTr("Off");
                return editName.length > 0 ? qsTr("Applied to logs: %1 · Editing: %2").arg(appliedText).arg(editName) : qsTr("Applied to logs: %1").arg(appliedText);
            }
        case 2:
            return qsTr("Scratchpad pipeline · %1 stages").arg(ScratchpadPipelineController.stages.length);
        case 3:
            return qsTr("%1 predefined filters · %2 pinned favorites").arg(PredefinedFiltersController.filters.length).arg(PredefinedFiltersController.favorites.length);
        case 4:
            return qsTr("Qt 6.8 · QLogg %1").arg(PreferencesController.appVersion);
        default:
            return "";
        }
    }

    readonly property string statusContextRight: {
        switch (ApplicationController.activeScreen) {
        case 1:
            return qsTr("Schema v1 · %1 rules/set max").arg(HighlightersController.maxRulesPerSet);
        case 2:
            return qsTr("UTF-8 · 16 MiB/stage cap");
        case 3:
            return qsTr("Archive cache: %1 / %2").arg(PredefinedFiltersController.usedText).arg(PredefinedFiltersController.quotaText);
        case 4:
            return PreferencesController.configReadOnly ? qsTr("config.json (read-only)") : qsTr("config.json (schema v%1)").arg(PreferencesController.configSchemaVersion);
        default:
            return "";
        }
    }

    function formatInteger(value) {
        const n = Math.trunc(Number(value));
        if (!Number.isFinite(n)) {
            return "0";
        }
        return n.toLocaleString(Qt.locale(), "f", 0);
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
            if (DesignTokens.isDark !== PreferencesController.isDarkTheme) {
                PreferencesController.theme = DesignTokens.isDark ? "dark" : "light";
            }
        }
    }

    // Customizable keyboard shortcuts (Items #73 & #79)
    Shortcut {
        sequences: window.resolvedSequences("open", window.shortcutsRevision)
        enabled: !window.shortcutsSuspended
        onActivated: {
            ApplicationController.setActiveScreen(0);
            mainViewer.openFileDialog();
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
            mainViewer.focusSearch();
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
            mainViewer.sendCurrentToScratchpad();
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

            MainLogViewerScreen {
                id: mainViewer

                objectName: "mainViewerScreen"
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: ApplicationController.activeScreen === 0
            }

            Loader {
                id: screenLoader

                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: ApplicationController.activeScreen !== 0
                active: ApplicationController.activeScreen !== 0
                asynchronous: false
                sourceComponent: {
                    switch (ApplicationController.activeScreen) {
                    case 1:
                        return highlightersComponent;
                    case 2:
                        return scratchpadComponent;
                    case 3:
                        return filtersComponent;
                    case 4:
                        return preferencesComponent;
                    default:
                        return null;
                    }
                }
            }
        }

        StatusBar {
            Layout.fillWidth: true
            activeScreen: ApplicationController.activeScreen
            contextLeftText: window.statusContextLeft
            contextRightText: window.statusContextRight
            fileSummary: window.activeTab ? (window.activeTab.filePath + " (" + window.activeTab.fileSizeText + ")") : qsTr("No file open")
            lineCountText: window.activeTab ? qsTr("%1 lines").arg(window.formatInteger(window.activeTab.totalLines)) : qsTr("0 lines")
            cursorText: window.activeTab ? qsTr("Ln %1, Col %2").arg(window.formatInteger(window.activeTab.cursorLine + 1)).arg(window.formatInteger(window.activeTab.leftColumn + 1)) : qsTr("Ln 1, Col 1")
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
        id: highlightersComponent

        HighlightersConfigScreen {}
    }

    Component {
        id: scratchpadComponent

        ScratchpadDecoderScreen {}
    }

    Component {
        id: filtersComponent

        PredefinedFiltersScreen {}
    }

    Component {
        id: preferencesComponent

        PreferencesSettingsScreen {}
    }
}
