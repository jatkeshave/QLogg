// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtTest
import QLogg.App
import QLogg.Ui

Item {
    id: root

    width: 1280
    height: 840

    readonly property string mainWindowUrl: "qrc:/qt/qml/QLogg/Ui/Main.qml"

    Component {
        id: mainViewerComponent

        MainLogViewerScreen {}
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

    Component {
        id: standaloneMainViewerComponent

        MainLogViewerScreen {
            width: 1200
            height: 800
        }
    }

    Component {
        id: standaloneHighlightersComponent

        HighlightersConfigScreen {
            width: 1200
            height: 800
        }
    }

    Component {
        id: standaloneScratchpadComponent

        ScratchpadDecoderScreen {
            width: 1200
            height: 800
        }
    }

    Component {
        id: standaloneFiltersComponent

        PredefinedFiltersScreen {
            width: 1200
            height: 800
        }
    }

    Component {
        id: standalonePreferencesComponent

        PreferencesSettingsScreen {
            width: 1200
            height: 800
        }
    }

    Component {
        id: navShellComponent

        Item {
            width: 1280
            height: 840

            NavigationRail {
                id: shellRail

                objectName: "navRail"
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: DesignTokens.railWidth
                activeScreen: ApplicationController.activeScreen
                liveActive: false
                onScreenSelected: function (idx) {
                    ApplicationController.setActiveScreen(idx);
                }
            }

            Loader {
                id: shellLoader

                objectName: "screenLoader"
                anchors.left: shellRail.right
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                asynchronous: false
                sourceComponent: {
                    switch (ApplicationController.activeScreen) {
                    case 0:
                        return mainViewerComponent;
                    case 1:
                        return highlightersComponent;
                    case 2:
                        return scratchpadComponent;
                    case 3:
                        return filtersComponent;
                    case 4:
                        return preferencesComponent;
                    default:
                        return mainViewerComponent;
                    }
                }
            }
        }
    }

    SignalSpy {
        id: railScreenSelectedSpy

        signalName: "screenSelected"
    }

    SignalSpy {
        id: activeScreenChangedSpy

        signalName: "activeScreenChanged"
    }

    SignalSpy {
        id: tabsChangedSpy

        signalName: "tabsChanged"
    }

    SignalSpy {
        id: searchResultsChangedSpy

        signalName: "resultsChanged"
    }

    SignalSpy {
        id: searchErrorChangedSpy

        signalName: "errorMessageChanged"
    }

    SignalSpy {
        id: highlightersRuleSetsSpy

        signalName: "ruleSetsChanged"
    }

    SignalSpy {
        id: highlightersActiveSetSpy

        signalName: "activeSetChanged"
    }

    SignalSpy {
        id: highlightersPreviewSpy

        signalName: "previewLinesChanged"
    }

    SignalSpy {
        id: highlightersErrorSpy

        signalName: "validationErrorChanged"
    }

    SignalSpy {
        id: scratchpadStagesSpy

        signalName: "stagesChanged"
    }

    SignalSpy {
        id: scratchpadOutputSpy

        signalName: "outputChanged"
    }

    SignalSpy {
        id: scratchpadErrorSpy

        signalName: "errorChanged"
    }

    SignalSpy {
        id: prefsThemeChangedSpy

        signalName: "themeChanged"
    }

    SignalSpy {
        id: designTokensDarkSpy

        signalName: "isDarkChanged"
    }

    SignalSpy {
        id: diagnosticsReportSpy

        signalName: "reportChanged"
    }

    SignalSpy {
        id: filtersChangedSpy

        signalName: "filtersChanged"
    }

    SignalSpy {
        id: filtersErrorSpy

        signalName: "errorMessageChanged"
    }

    TestCase {
        name: "NavigationAndScreensTests"
        when: windowShown

        function cleanup() {
            while (ApplicationController.tabCount > 0) {
                ApplicationController.closeTab(0);
            }
            ApplicationController.setActiveScreen(0);
            ScratchpadPipelineController.clear();
            ScratchpadPipelineController.clearStages();
            PredefinedFiltersController.searchQuery = "";
            PredefinedFiltersController.clearError();
            HighlightersController.clearValidationError();
            PreferencesController.theme = "dark";
            DesignTokens.isDark = true;
        }

        function test_mainWindowCompilesAndSwitchesScreens() {
            let comp = Qt.createComponent(root.mainWindowUrl);
            tryCompare(comp, "status", Component.Ready);
            verify(comp.status === Component.Ready, comp.errorString());

            let win = comp.createObject(null) as Window;
            verify(win !== null);
            compare(win.title, qsTr("QLogg"));

            let mainViewer = findChild(win.contentItem, "mainViewerScreen");
            verify(mainViewer !== null);
            verify(mainViewer.visible);

            activeScreenChangedSpy.target = ApplicationController;
            activeScreenChangedSpy.clear();

            const sequence = [1, 2, 3, 4, 0];
            for (let i = 0; i < sequence.length; ++i) {
                ApplicationController.setActiveScreen(sequence[i]);
                tryCompare(ApplicationController, "activeScreen", sequence[i]);
                compare(mainViewer.visible, sequence[i] === 0);
            }
            tryCompare(activeScreenChangedSpy, "count", sequence.length);
            verify(findChild(win.contentItem, "mainViewerScreen") === mainViewer);
            verify(mainViewer.visible);

            const formattedLines = win.formatInteger(39730700);
            verify(formattedLines.indexOf("e+") < 0, "Expected non-scientific integer: " + formattedLines);
            compare(formattedLines.replace(/[^0-9]/g, ""), "39730700");

            win.destroy();
            comp.destroy();
        }

        function test_navigationRailSwitchesAllFiveRealScreens() {
            let shell = createTemporaryObject(navShellComponent, root);
            verify(!!shell, "Component exists");

            let rail = findChild(shell, "navRail");
            verify(!!rail, "Object exists");
            let loader = findChild(shell, "screenLoader");
            verify(!!loader, "Object exists");

            railScreenSelectedSpy.target = rail;
            railScreenSelectedSpy.clear();
            activeScreenChangedSpy.target = ApplicationController;
            activeScreenChangedSpy.clear();

            tryCompare(loader, "status", Loader.Ready);
            verify(loader.item instanceof MainLogViewerScreen);
            verify(!(loader.item instanceof PlaceholderScreen));

            const navTargets = [1, 2, 3, 4, 0];

            for (let i = 0; i < navTargets.length; ++i) {
                const targetIndex = navTargets[i];
                let navItem = findChild(rail, "navItem_" + targetIndex);
                verify(navItem !== null, "navItem_" + targetIndex + " exists");
                mouseClick(navItem, navItem.width / 2, navItem.height / 2);
                tryCompare(railScreenSelectedSpy, "count", i + 1);
                tryCompare(ApplicationController, "activeScreen", targetIndex);
                tryCompare(loader, "status", Loader.Ready);
                verify(loader.item !== null);
                verify(!(loader.item instanceof PlaceholderScreen));

                if (targetIndex === 0) {
                    verify(loader.item instanceof MainLogViewerScreen);
                } else if (targetIndex === 1) {
                    verify(loader.item instanceof HighlightersConfigScreen);
                } else if (targetIndex === 2) {
                    verify(loader.item instanceof ScratchpadDecoderScreen);
                } else if (targetIndex === 3) {
                    verify(loader.item instanceof PredefinedFiltersScreen);
                } else if (targetIndex === 4) {
                    verify(loader.item instanceof PreferencesSettingsScreen);
                }
            }

            tryCompare(activeScreenChangedSpy, "count", navTargets.length);

            designTokensDarkSpy.target = DesignTokens;
            designTokensDarkSpy.clear();
            const originalDark = DesignTokens.isDark;
            let themeBtn = findChild(rail, "themeToggleButton");
            verify(themeBtn !== null, "themeToggleButton exists");
            mouseClick(themeBtn, themeBtn.width / 2, themeBtn.height / 2);
            tryCompare(designTokensDarkSpy, "count", 1);
            tryCompare(DesignTokens, "isDark", !originalDark);
            DesignTokens.isDark = originalDark;
        }

        function test_screen1SearchAndEngineBadge() {
            let viewer = createTemporaryObject(standaloneMainViewerComponent, root);
            verify(!!viewer, "Component exists");

            tabsChangedSpy.target = ApplicationController;
            tabsChangedSpy.clear();

            ApplicationController.openFiles([qloggTestSetup.sampleLogUrl]);
            tryCompare(tabsChangedSpy, "count", 1);
            tryCompare(ApplicationController, "tabCount", 1);

            let tab = ApplicationController.activeTab;
            verify(tab !== null);
            tryCompare(viewer, "activeTab", tab);
            tryCompare(tab, "isIndexing", false);
            tryCompare(tab, "totalLines", 6);

            searchResultsChangedSpy.target = tab.search;
            searchResultsChangedSpy.clear();

            tab.search.pattern = "ERROR";
            tab.search.isRegex = false;
            tab.search.caseSensitive = true;
            tab.search.runSearch();

            tryCompare(tab.search, "isSearching", false);
            tryCompare(tab.search, "matchCount", 2);
            verify(searchResultsChangedSpy.count >= 1);
            compare(tab.search.errorMessage, "");

            const badge = tab.search.engineBadgeText;
            verify(badge.length > 0);
            verify(badge.indexOf("Vectorscan") >= 0 || badge.indexOf("PCRE2") >= 0);
        }

        function test_screen1CombineOrValidAndRejections() {
            let viewer = createTemporaryObject(standaloneMainViewerComponent, root);
            verify(!!viewer, "Component exists");

            ApplicationController.openFiles([qloggTestSetup.sampleLogUrl]);
            tryCompare(ApplicationController, "tabCount", 1);

            let tab = ApplicationController.activeTab;
            verify(tab !== null);
            tryCompare(tab, "isIndexing", false);
            tryCompare(tab, "totalLines", 6);

            tab.search.pattern = "ERROR";
            tab.search.isRegex = false;
            tab.search.caseSensitive = true;

            searchResultsChangedSpy.target = tab.search;
            searchResultsChangedSpy.clear();
            searchErrorChangedSpy.target = tab.search;
            searchErrorChangedSpy.clear();

            compare(tab.search.combineOrWith("FATAL", false), true);
            compare(tab.search.isRegex, true);
            compare(tab.search.pattern, "(?:ERROR)|(?:FATAL)");
            compare(tab.search.errorMessage, "");

            tab.search.runSearch();
            tryCompare(tab.search, "isSearching", false);
            tryCompare(tab.search, "matchCount", 3);

            const activePattern = tab.search.pattern;

            searchErrorChangedSpy.clear();
            compare(tab.search.combineOrWith("(err)\\1", true), false);
            tryCompare(searchErrorChangedSpy, "count", 1);
            verify(tab.search.errorMessage.length > 0);
            verify(tab.search.errorMessage.indexOf("\\1") >= 0);
            compare(tab.search.pattern, activePattern);

            searchErrorChangedSpy.clear();
            compare(tab.search.combineOrWith("(?x)timeout # trailing comment", true), false);
            tryCompare(searchErrorChangedSpy, "count", 1);
            verify(tab.search.errorMessage.length > 0);
            verify(tab.search.errorMessage.indexOf("#") >= 0);
            compare(tab.search.pattern, activePattern);
        }

        function test_screen2HighlightersSetsValidationReorderingAndPreview() {
            let screen = createTemporaryObject(standaloneHighlightersComponent, root);
            verify(!!screen, "Component exists");

            verify(screen.ruleSets.length >= 1);
            compare(screen.activeSetIndex, 0);
            compare(screen.previewLines.length, 4);
            verify(screen.previewLines[2].spans.length >= 1);
            verify(screen.previewHtml(screen.previewLines[2]).indexOf("<span style=\"") >= 0);

            highlightersRuleSetsSpy.target = HighlightersController;
            highlightersRuleSetsSpy.clear();
            highlightersActiveSetSpy.target = HighlightersController;
            highlightersActiveSetSpy.clear();
            highlightersPreviewSpy.target = HighlightersController;
            highlightersPreviewSpy.clear();
            highlightersErrorSpy.target = HighlightersController;
            highlightersErrorSpy.clear();

            const initialSetCount = screen.ruleSets.length;
            compare(HighlightersController.addSet("Incident Triage"), true);
            tryCompare(highlightersRuleSetsSpy, "count", 1);
            compare(screen.ruleSets.length, initialSetCount + 1);
            compare(screen.activeSetIndex, initialSetCount);
            compare(HighlightersController.activeSetName, "Incident Triage");

            highlightersActiveSetSpy.clear();
            HighlightersController.selectSet(0);
            tryCompare(highlightersActiveSetSpy, "count", 1);
            compare(screen.activeSetIndex, 0);

            highlightersActiveSetSpy.clear();
            HighlightersController.selectSet(initialSetCount);
            tryCompare(highlightersActiveSetSpy, "count", 1);
            compare(screen.activeSetIndex, initialSetCount);

            compare(HighlightersController.addRule(), true);
            compare(HighlightersController.updateRule(0, {
                pattern: "WARN",
                isRegex: false,
                fgColor: "#FCD34D"
            }), true);
            compare(HighlightersController.addRule(), true);
            compare(HighlightersController.updateRule(1, {
                pattern: "ERROR",
                isRegex: false,
                fgColor: "#FCA5A5"
            }), true);
            compare(screen.rules.length, 2);
            compare(screen.rules[0].pattern, "WARN");
            compare(screen.rules[1].pattern, "ERROR");

            highlightersPreviewSpy.clear();
            compare(HighlightersController.moveRuleUp(1), true);
            tryCompare(highlightersPreviewSpy, "count", 1);
            compare(screen.rules[0].pattern, "ERROR");
            compare(screen.rules[1].pattern, "WARN");

            highlightersPreviewSpy.clear();
            compare(HighlightersController.moveRuleDown(0), true);
            tryCompare(highlightersPreviewSpy, "count", 1);
            compare(screen.rules[0].pattern, "WARN");
            compare(screen.rules[1].pattern, "ERROR");

            compare(screen.previewLines.length, 4);
            verify(screen.previewLines[1].spans.length >= 1);
            verify(screen.previewLines[2].spans.length >= 1);

            highlightersErrorSpy.clear();
            compare(HighlightersController.updateRule(0, {
                fgColor: "#ZZZ"
            }), false);
            tryCompare(highlightersErrorSpy, "count", 1);
            verify(HighlightersController.validationError.length > 0);
            verify(HighlightersController.validationError.indexOf("#ZZZ") >= 0);
            compare(HighlightersController.saveRuleSet(), false);

            compare(HighlightersController.updateRule(0, {
                fgColor: "#FCD34D"
            }), true);
            compare(HighlightersController.validationError, "");

            // Save activates the newly saved rule set on ApplicationController.
            compare(HighlightersController.saveRuleSet(), true);
            compare(ApplicationController.activeHighlighterName, "Incident Triage");
            compare(screen.appliedSetIndex, initialSetCount);

            // Explicitly switching back updates appliedSetIndex and persists cleanly.
            ApplicationController.setActiveHighlighterIndex(0);
            compare(ApplicationController.activeHighlighterIndex, 0);
            compare(screen.appliedSetIndex, 0);

            compare(HighlightersController.deleteSet(initialSetCount), true);
            compare(HighlightersController.saveRuleSet(), true);
            compare(screen.ruleSets.length, initialSetCount);
            compare(screen.activeSetIndex, 0);
        }

        function test_screen3ScratchpadChainAndStageErrorPreservation() {
            let screen = createTemporaryObject(standaloneScratchpadComponent, root);
            verify(!!screen, "Component exists");

            scratchpadStagesSpy.target = ScratchpadPipelineController;
            scratchpadStagesSpy.clear();
            scratchpadOutputSpy.target = ScratchpadPipelineController;
            scratchpadOutputSpy.clear();
            scratchpadErrorSpy.target = ScratchpadPipelineController;
            scratchpadErrorSpy.clear();

            // Base64 of {"service":"auth","ok":true}
            ScratchpadPipelineController.rawInput = "eyJzZXJ2aWNlIjoiYXV0aCIsIm9rIjp0cnVlfQ==";
            compare(ScratchpadPipelineController.addStage("base64"), true);
            compare(ScratchpadPipelineController.addStage("json"), true);
            tryCompare(scratchpadStagesSpy, "count", 2);
            tryCompare(screen, "running", false);
            tryCompare(ScratchpadPipelineController, "errorMessage", "");
            compare(screen.errorStageIndex, -1);
            compare(screen.errorBannerText, "");
            verify(screen.hasOutput);
            verify(ScratchpadPipelineController.outputPreview.indexOf("\"service\": \"auth\"") >= 0);
            verify(ScratchpadPipelineController.outputPreview.indexOf("\"ok\": true") >= 0);
            tryCompare(screen, "isValidJsonOutput", true);
            verify(screen.highlightedOutputHtml.indexOf("<span style=\"color:") >= 0);

            // Base64 of not-valid-json-payload -> stage 0 succeeds, stage 1 (json) fails
            scratchpadErrorSpy.clear();
            scratchpadOutputSpy.clear();
            ScratchpadPipelineController.rawInput = "bm90LXZhbGlkLWpzb24tcGF5bG9hZA==";
            tryCompare(screen, "running", false);
            tryCompare(screen, "errorStageIndex", 1);
            verify(scratchpadErrorSpy.count >= 1);
            verify(scratchpadOutputSpy.count >= 1);
            verify(ScratchpadPipelineController.errorMessage.length > 0);
            verify(screen.errorBannerText.length > 0);
            verify(screen.errorBannerText.indexOf("preserving stage 1 output") >= 0);
            tryCompare(ScratchpadPipelineController, "outputPreview", "not-valid-json-payload");
        }

        function test_screen4PreferencesThemeDiagnosticsAndNotices() {
            let comp = Qt.createComponent(root.mainWindowUrl);
            tryCompare(comp, "status", Component.Ready);
            verify(comp.status === Component.Ready, comp.errorString());

            let win = comp.createObject(null);
            verify(win !== null);

            let prefsScreen = createTemporaryObject(standalonePreferencesComponent, root);
            verify(!!prefsScreen, "Component exists");

            prefsThemeChangedSpy.target = PreferencesController;
            prefsThemeChangedSpy.clear();
            designTokensDarkSpy.target = DesignTokens;
            designTokensDarkSpy.clear();
            diagnosticsReportSpy.target = DiagnosticsReporter;
            diagnosticsReportSpy.clear();

            compare(PreferencesController.theme, "dark");
            compare(DesignTokens.isDark, true);
            compare(DesignTokens.surfaceLowest, Qt.color("#000F21"));

            PreferencesController.theme = "light";
            tryCompare(prefsThemeChangedSpy, "count", 1);
            tryCompare(designTokensDarkSpy, "count", 1);
            tryCompare(DesignTokens, "isDark", false);
            compare(PreferencesController.isDarkTheme, false);
            compare(DesignTokens.surfaceLowest, Qt.color("#FFFFFF"));

            PreferencesController.theme = "system";
            compare(PreferencesController.theme, "system");

            const origOverview = PreferencesController.showOverviewBar;
            PreferencesController.showOverviewBar = !origOverview;
            compare(PreferencesController.showOverviewBar, !origOverview);
            PreferencesController.showOverviewBar = origOverview;

            PreferencesController.theme = "dark";
            tryCompare(DesignTokens, "isDark", true);
            compare(PreferencesController.isDarkTheme, true);

            prefsScreen.selectCategory(5);
            compare(prefsScreen.activeCategory, 5);
            tryCompare(diagnosticsReportSpy, "count", 1);

            const report = DiagnosticsReporter.reportText;
            verify(report.indexOf("0.1.0") >= 0);
            verify(report.indexOf("Qt Compile Version:") >= 0);
            verify(report.indexOf("Qt Runtime Version:") >= 0);
            verify(report.indexOf("Vectorscan Compiled:") >= 0);
            verify(report.indexOf("Vectorscan Version:") >= 0);
            verify(report.indexOf("libpcre2-8 Version:") >= 0);
            verify(report.indexOf("libpcre2-8 JIT Probe:") >= 0);

            const notices = PreferencesController.thirdPartyNoticesText;
            verify(notices.length > 0);
            verify(notices.indexOf("Apache-2.0") >= 0);
            verify(notices.indexOf("Qt 6") >= 0);

            win.destroy();
            comp.destroy();
        }

        function test_screen5PredefinedFiltersCrudAndPortalRejection() {
            let screen = createTemporaryObject(standaloneFiltersComponent, root);
            verify(!!screen, "Component exists");

            filtersChangedSpy.target = PredefinedFiltersController;
            filtersChangedSpy.clear();
            filtersErrorSpy.target = PredefinedFiltersController;
            filtersErrorSpy.clear();

            compare(screen.filters.length, 6);
            const expectedNames = ["ERROR", "FATAL", "Exception", "timeout", "HTTP 5xx", "OOM"];
            for (let i = 0; i < expectedNames.length; ++i) {
                compare(screen.filters[i].name, expectedNames[i]);
            }

            filtersChangedSpy.clear();
            compare(PredefinedFiltersController.createFilter("TLS Handshake", "SSL_ERROR|TLS handshake failed", true, false), true);
            tryCompare(filtersChangedSpy, "count", 1);
            compare(screen.filters.length, 7);

            filtersChangedSpy.clear();
            PredefinedFiltersController.searchQuery = "TLS Handshake";
            tryCompare(filtersChangedSpy, "count", 1);
            compare(screen.filters.length, 1);
            compare(screen.filters[0].name, "TLS Handshake");

            const createdId = screen.filters[0].id;
            verify(createdId.length > 0);

            PredefinedFiltersController.searchQuery = "";
            compare(screen.filters.length, 7);

            filtersChangedSpy.clear();
            compare(PredefinedFiltersController.deleteFilter(createdId), true);
            tryCompare(filtersChangedSpy, "count", 1);
            compare(screen.filters.length, 6);

            filtersErrorSpy.clear();
            const portalPath = "/run/user/1000/doc/abc12345/server.log";
            compare(PredefinedFiltersController.toggleFavorite(portalPath, false), false);
            tryCompare(filtersErrorSpy, "count", 1);
            verify(PredefinedFiltersController.errorMessage.length > 0);
            compare(PredefinedFiltersController.isFavorite(portalPath), false);

            PredefinedFiltersController.clearError();
            compare(PredefinedFiltersController.errorMessage, "");
        }
    }
}
