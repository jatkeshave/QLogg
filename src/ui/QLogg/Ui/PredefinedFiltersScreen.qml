// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import QtQuick.Layouts
import QLogg.App

Rectangle {
    id: root

    readonly property var filters: PredefinedFiltersController.filters
    readonly property var favorites: PredefinedFiltersController.favorites
    readonly property var stagedArchives: PredefinedFiltersController.stagedArchives
    readonly property bool hasActiveTab: ApplicationController.activeTab !== null
    readonly property real cacheRatio: PredefinedFiltersController.quotaBytes > 0 ? Math.min(1, PredefinedFiltersController.usedBytes / PredefinedFiltersController.quotaBytes) : 0
    readonly property int cardColumns: contentFlick.width >= 960 ? 3 : (contentFlick.width >= 640 ? 2 : 1)

    property bool newFilterFormVisible: false
    property string cacheSummaryText: ""
    property string pendingDeleteId: ""
    property string pendingDeleteName: ""

    color: DesignTokens.surface

    function formatBytes(bytes) {
        const value = Number(bytes);
        if (value < 1024) {
            return qsTr("%1 B").arg(value);
        }
        if (value < 1024 * 1024) {
            return qsTr("%1 KiB").arg((value / 1024).toFixed(1));
        }
        if (value < 1024 * 1024 * 1024) {
            return qsTr("%1 MiB").arg((value / (1024 * 1024)).toFixed(1));
        }
        return qsTr("%1 GiB").arg((value / (1024 * 1024 * 1024)).toFixed(2));
    }

    function archivePath(entry) {
        if (!entry) {
            return "";
        }
        const source = entry.sourcePath !== undefined && entry.sourcePath !== null ? String(entry.sourcePath) : "";
        if (source.length > 0) {
            return source;
        }
        return entry.contentPath !== undefined && entry.contentPath !== null ? String(entry.contentPath) : "";
    }

    function isPathFavorited(path, favoritesList) {
        if (path.length === 0 || !favoritesList) {
            return false;
        }
        for (let i = 0; i < favoritesList.length; ++i) {
            const entry = favoritesList[i];
            if (entry && String(entry.path) === path) {
                return true;
            }
        }
        return false;
    }

    function resetNewFilterForm() {
        newFilterName.text = "";
        newFilterPattern.text = "";
        newFilterRegex.checked = false;
        newFilterCase.checked = false;
    }

    function submitNewFilter() {
        const trimmedName = newFilterName.text.trim();
        if (trimmedName.length === 0 || newFilterPattern.text.length === 0) {
            return;
        }
        if (PredefinedFiltersController.createFilter(trimmedName, newFilterPattern.text, newFilterRegex.checked, newFilterCase.checked)) {
            root.resetNewFilterForm();
            root.newFilterFormVisible = false;
        }
    }

    function clearCache() {
        const result = PredefinedFiltersController.clearArchiveCache();
        const removed = result && result.removedBytes !== undefined ? Number(result.removedBytes) : 0;
        const skippedDirs = result && result.skippedLockedDirs !== undefined ? Number(result.skippedLockedDirs) : 0;
        const skippedBytes = result && result.skippedLockedBytes !== undefined ? Number(result.skippedLockedBytes) : 0;
        if (skippedDirs === 1) {
            root.cacheSummaryText = qsTr("Removed %1 from the archive cache. Skipped 1 locked staging directory (%2) held by an open tab.").arg(root.formatBytes(removed)).arg(root.formatBytes(skippedBytes));
        } else if (skippedDirs > 1) {
            root.cacheSummaryText = qsTr("Removed %1 from the archive cache. Skipped %2 locked staging directories (%3) held by open tabs.").arg(root.formatBytes(removed)).arg(skippedDirs).arg(root.formatBytes(skippedBytes));
        } else {
            root.cacheSummaryText = qsTr("Removed %1 from the archive cache. No locked staging directories were skipped.").arg(root.formatBytes(removed));
        }
    }

    Component.onCompleted: PredefinedFiltersController.refreshStagedArchives()

    Connections {
        target: PredefinedFiltersController

        function onSearchQueryChanged() {
            if (searchField.text !== PredefinedFiltersController.searchQuery) {
                searchField.text = PredefinedFiltersController.searchQuery;
            }
        }
    }

    component MaterialCheckBox: CheckBox {
        id: checkRoot

        spacing: DesignTokens.space8
        hoverEnabled: true

        indicator: Rectangle {
            implicitWidth: 16
            implicitHeight: 16
            x: checkRoot.leftPadding
            y: checkRoot.topPadding + (checkRoot.availableHeight - height) / 2
            radius: 4
            color: checkRoot.checked ? DesignTokens.primary : DesignTokens.surfaceLowest
            border.width: checkRoot.activeFocus ? 2 : 1
            border.color: checkRoot.activeFocus ? DesignTokens.secondary : (checkRoot.checked ? DesignTokens.primary : DesignTokens.outline)

            Text {
                anchors.centerIn: parent
                visible: checkRoot.checked
                text: "✓"
                font.family: DesignTokens.fontUi
                font.pixelSize: 11
                font.weight: Font.Bold
                color: DesignTokens.onPrimary
                Accessible.ignored: true
            }
        }

        contentItem: Text {
            leftPadding: 16 + checkRoot.spacing
            text: checkRoot.text
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            color: DesignTokens.textPrimary
            verticalAlignment: Text.AlignVCenter
        }
    }

    component SectionHeader: Text {
        id: sectionHeaderRoot

        font.family: DesignTokens.fontDisplay
        font.pixelSize: DesignTokens.fontSizeHeadlineMd
        font.weight: DesignTokens.fontWeightHeadline
        color: DesignTokens.textPrimary
        Accessible.role: Accessible.StaticText
        Accessible.name: sectionHeaderRoot.text
    }

    component EmptyRow: Text {
        Layout.fillWidth: true
        Layout.margins: DesignTokens.space20
        font.family: DesignTokens.fontUi
        font.pixelSize: DesignTokens.fontSizeBody
        color: DesignTokens.textSecondary
        wrapMode: Text.WordWrap
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Full-width Stitch page header
        QLoggPageHeader {
            Layout.fillWidth: true
            title: qsTr("Predefined Filters & Archives")
            subtitle: qsTr("Launch saved regex expressions or reopen pinned favorite logs and compressed archives.")

            QLoggButton {
                text: root.newFilterFormVisible ? qsTr("Close form") : qsTr("New filter")
                variant: root.newFilterFormVisible ? "outlined" : "primary"
                iconSource: root.newFilterFormVisible ? "qrc:/qt/qml/QLogg/Ui/assets/icons/close.svg" : "qrc:/qt/qml/QLogg/Ui/assets/icons/add.svg"
                Accessible.name: root.newFilterFormVisible ? qsTr("Close the new filter form") : qsTr("Create a new predefined filter")
                onClicked: {
                    root.newFilterFormVisible = !root.newFilterFormVisible;
                    if (root.newFilterFormVisible) {
                        root.resetNewFilterForm();
                        newFilterName.forceActiveFocus();
                    }
                }
            }
        }

        StatusBanner {
            Layout.fillWidth: true
            severity: "error"
            message: PredefinedFiltersController.errorMessage
            dismissible: true
            onDismissed: PredefinedFiltersController.clearError()
        }

        StatusBanner {
            Layout.fillWidth: true
            severity: "info"
            message: root.cacheSummaryText
            dismissible: true
            onDismissed: root.cacheSummaryText = ""
        }

        Flickable {
            id: contentFlick

            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: contentFlick.width
            contentHeight: contentColumn.implicitHeight + 2 * DesignTokens.space24
            boundsBehavior: Flickable.StopAtBounds
            clip: true

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
            }

            ColumnLayout {
                id: contentColumn

                x: DesignTokens.space24
                y: DesignTokens.space24
                width: contentFlick.width - 2 * DesignTokens.space24
                spacing: DesignTokens.space24

                // Collapsible New Filter form inside QLoggCard
                QLoggCard {
                    Layout.fillWidth: true
                    visible: root.newFilterFormVisible
                    title: qsTr("New predefined filter")
                    highlighted: true
                    Accessible.role: Accessible.Form
                    Accessible.name: qsTr("New predefined filter")

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: DesignTokens.space12

                        QLoggTextField {
                            id: newFilterName

                            Layout.preferredWidth: 240
                            placeholderText: qsTr("Filter name")
                            maximumLength: 80
                            Accessible.name: qsTr("New filter name")
                            onAccepted: newFilterPattern.forceActiveFocus()
                        }

                        QLoggTextField {
                            id: newFilterPattern

                            Layout.fillWidth: true
                            monospace: true
                            placeholderText: newFilterRegex.checked ? qsTr("Regular expression (libpcre2-8)") : qsTr("Literal substring")
                            Accessible.name: qsTr("New filter pattern")
                            onAccepted: root.submitNewFilter()
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: DesignTokens.space16

                        MaterialCheckBox {
                            id: newFilterRegex

                            text: qsTr("Regular expression")
                            Accessible.name: qsTr("Treat new filter pattern as a regular expression")
                        }

                        MaterialCheckBox {
                            id: newFilterCase

                            text: qsTr("Case sensitive")
                            Accessible.name: qsTr("Match new filter pattern case sensitively")
                        }

                        Item {
                            Layout.fillWidth: true
                        }

                        QLoggButton {
                            text: qsTr("Cancel")
                            variant: "outlined"
                            compact: true
                            Accessible.name: qsTr("Cancel creating a filter")
                            onClicked: root.newFilterFormVisible = false
                        }

                        QLoggButton {
                            text: qsTr("Create filter")
                            variant: "primary"
                            compact: true
                            enabled: newFilterName.text.trim().length > 0 && newFilterPattern.text.length > 0
                            Accessible.name: qsTr("Create the predefined filter")
                            onClicked: root.submitNewFilter()
                        }
                    }
                }

                // Section 1: Predefined Regex Filters (inline search bar per Stitch)
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: DesignTokens.space16

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: DesignTokens.space16

                        SectionHeader {
                            Layout.fillWidth: true
                            text: qsTr("Predefined Regex Filters")
                        }

                        QLoggTextField {
                            id: searchField

                            Layout.preferredWidth: 288
                            leadingIcon: "qrc:/qt/qml/QLogg/Ui/assets/icons/search.svg"
                            placeholderText: qsTr("Filter saved expressions…")
                            Accessible.role: Accessible.EditableText
                            Accessible.name: qsTr("Search predefined filters")
                            Component.onCompleted: searchField.text = PredefinedFiltersController.searchQuery
                            onTextEdited: PredefinedFiltersController.searchQuery = searchField.text
                        }
                    }

                    // Responsive 3-column predefined regex filter cards
                    GridLayout {
                        Layout.fillWidth: true
                        columns: root.cardColumns
                        columnSpacing: DesignTokens.space16
                        rowSpacing: DesignTokens.space16

                        Accessible.role: Accessible.List
                        Accessible.name: qsTr("Predefined regex filter cards")

                        Repeater {
                            model: root.filters

                            delegate: QLoggCard {
                                id: card

                                required property var modelData
                                readonly property string filterId: card.modelData ? String(card.modelData.id) : ""
                                readonly property string filterName: card.modelData ? String(card.modelData.name) : ""
                                readonly property string filterPattern: card.modelData ? String(card.modelData.pattern) : ""
                                readonly property bool filterIsRegex: card.modelData ? Boolean(card.modelData.isRegex) : false
                                readonly property bool filterCaseSensitive: card.modelData ? Boolean(card.modelData.caseSensitive) : false

                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.preferredWidth: 100
                                cardPadding: DesignTokens.space16
                                showHeaderDivider: false

                                Accessible.role: Accessible.ListItem
                                Accessible.name: qsTr("%1: %2").arg(card.filterName).arg(card.filterPattern)

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Text {
                                        Layout.fillWidth: true
                                        text: card.filterName
                                        font.family: DesignTokens.fontDisplay
                                        font.pixelSize: DesignTokens.fontSizeTitleLg
                                        font.weight: DesignTokens.fontWeightTitle
                                        color: DesignTokens.textPrimary
                                        elide: Text.ElideRight
                                        Accessible.ignored: true
                                    }

                                    QLoggChip {
                                        pill: true
                                        tone: card.filterIsRegex ? "error" : "info"
                                        text: card.filterIsRegex ? qsTr("Regex") : qsTr("Literal")
                                    }

                                    QLoggChip {
                                        visible: card.filterCaseSensitive
                                        pill: true
                                        tone: "neutral"
                                        monospace: true
                                        text: "Aa"
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 34
                                    radius: DesignTokens.radiusSm
                                    color: DesignTokens.surfaceLow
                                    border.width: 1
                                    border.color: DesignTokens.outline

                                    Text {
                                        anchors.fill: parent
                                        anchors.leftMargin: DesignTokens.space8
                                        anchors.rightMargin: DesignTokens.space8
                                        text: card.filterPattern
                                        font.family: DesignTokens.fontMono
                                        font.pixelSize: DesignTokens.fontSizeMonoSm
                                        color: DesignTokens.textPrimary
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                        Accessible.ignored: true
                                    }
                                }

                                Item {
                                    Layout.fillHeight: true
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.topMargin: DesignTokens.space4
                                    spacing: DesignTokens.space8

                                    QLoggIconButton {
                                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/delete.svg"
                                        iconSize: 16
                                        destructiveHover: true
                                        Accessible.name: qsTr("Delete filter %1").arg(card.filterName)
                                        onClicked: {
                                            root.pendingDeleteId = card.filterId;
                                            root.pendingDeleteName = card.filterName;
                                            deleteFilterDialog.open();
                                        }
                                    }

                                    Item {
                                        Layout.fillWidth: true
                                    }

                                    QLoggButton {
                                        text: qsTr("Combine OR")
                                        variant: "tonal"
                                        compact: true
                                        enabled: root.hasActiveTab
                                        Accessible.name: qsTr("Combine %1 with the active search using OR").arg(card.filterName)
                                        onClicked: PredefinedFiltersController.combineOrWithActiveTab(card.filterId)
                                    }

                                    QLoggButton {
                                        text: qsTr("Apply filter")
                                        variant: "primary"
                                        compact: true
                                        enabled: root.hasActiveTab
                                        Accessible.name: qsTr("Apply %1 to the active tab").arg(card.filterName)
                                        onClicked: PredefinedFiltersController.applyToActiveTab(card.filterId)
                                    }
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: root.filters.length === 0
                        text: PredefinedFiltersController.searchQuery.length > 0 ? qsTr("No filters match “%1”.").arg(PredefinedFiltersController.searchQuery) : qsTr("No predefined filters. Click “New filter” to create one.")
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeBody
                        color: DesignTokens.textSecondary
                        wrapMode: Text.WordWrap
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: !root.hasActiveTab && root.filters.length > 0
                        text: qsTr("Open a log tab to apply or combine filters.")
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.textSecondary
                    }
                }

                // Section 2: Pinned Favorites
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: DesignTokens.space12

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: DesignTokens.space12

                        SectionHeader {
                            Layout.fillWidth: true
                            text: qsTr("Pinned Favorites")
                        }

                        QLoggButton {
                            id: pinActiveButton

                            readonly property string activePath: root.hasActiveTab ? ApplicationController.activeTab.filePath : ""
                            readonly property bool activePinned: root.isPathFavorited(pinActiveButton.activePath, root.favorites)

                            text: pinActiveButton.activePinned ? qsTr("Unpin active tab") : qsTr("Pin active tab")
                            variant: "outlined"
                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/star-filled.svg"
                            hasIconTint: pinActiveButton.activePinned
                            iconTint: DesignTokens.primary
                            compact: true
                            enabled: pinActiveButton.activePath.length > 0
                            Accessible.name: pinActiveButton.activePinned ? qsTr("Unpin the active log tab from favorites") : qsTr("Pin the active log tab to favorites")
                            onClicked: PredefinedFiltersController.toggleFavorite(pinActiveButton.activePath, false)
                        }
                    }

                    QLoggCard {
                        Layout.fillWidth: true
                        cardPadding: 0
                        clip: true

                        EmptyRow {
                            visible: root.favorites.length === 0
                            text: qsTr("No pinned favorites. Pin the active tab or a staged archive below.")
                        }

                        Repeater {
                            model: root.favorites

                            delegate: Item {
                                id: favoriteRow

                                required property var modelData
                                required property int index
                                readonly property string favPath: favoriteRow.modelData ? String(favoriteRow.modelData.path) : ""
                                readonly property string favName: favoriteRow.modelData && favoriteRow.modelData.displayName !== undefined && favoriteRow.modelData.displayName !== null ? String(favoriteRow.modelData.displayName) : ""
                                readonly property bool favIsArchive: favoriteRow.modelData ? Boolean(favoriteRow.modelData.isArchive) : false
                                readonly property bool favExists: favoriteRow.modelData ? Boolean(favoriteRow.modelData.exists) : false

                                Layout.fillWidth: true
                                implicitHeight: 60

                                Accessible.role: Accessible.ListItem
                                Accessible.name: qsTr("Favorite %1, %2").arg(favoriteRow.favName).arg(favoriteRow.favPath)

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    height: 1
                                    visible: favoriteRow.index > 0
                                    color: DesignTokens.outline
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: DesignTokens.space20
                                    anchors.rightMargin: DesignTokens.space20
                                    spacing: DesignTokens.space12

                                    Item {
                                        Layout.preferredWidth: 20
                                        Layout.preferredHeight: 20

                                        Image {
                                            id: favIconImg

                                            anchors.fill: parent
                                            source: favoriteRow.favIsArchive ? "qrc:/qt/qml/QLogg/Ui/assets/icons/archive.svg" : "qrc:/qt/qml/QLogg/Ui/assets/icons/star-filled.svg"
                                            sourceSize: Qt.size(20, 20)
                                            visible: false
                                            Accessible.ignored: true
                                        }

                                        MultiEffect {
                                            anchors.fill: favIconImg
                                            source: favIconImg
                                            colorization: 1.0
                                            colorizationColor: favoriteRow.favIsArchive ? DesignTokens.secondary : DesignTokens.primary
                                            Accessible.ignored: true
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Text {
                                            Layout.fillWidth: true
                                            text: favoriteRow.favName.length > 0 ? favoriteRow.favName : favoriteRow.favPath
                                            font.family: DesignTokens.fontUi
                                            font.pixelSize: DesignTokens.fontSizeTitleMd
                                            font.weight: Font.DemiBold
                                            color: DesignTokens.textPrimary
                                            elide: Text.ElideMiddle
                                            Accessible.ignored: true
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: favoriteRow.favPath
                                            font.family: DesignTokens.fontMono
                                            font.pixelSize: DesignTokens.fontSizeMonoSm
                                            color: DesignTokens.textSecondary
                                            elide: Text.ElideMiddle
                                            Accessible.ignored: true
                                        }
                                    }

                                    QLoggChip {
                                        visible: favoriteRow.favIsArchive
                                        pill: true
                                        tone: "info"
                                        text: qsTr("archive")
                                    }

                                    QLoggChip {
                                        visible: !favoriteRow.favExists
                                        pill: true
                                        tone: "warn"
                                        text: qsTr("missing")
                                    }

                                    QLoggButton {
                                        text: qsTr("Unpin")
                                        variant: "ghost"
                                        compact: true
                                        Accessible.name: qsTr("Remove %1 from favorites").arg(favoriteRow.favName)
                                        onClicked: PredefinedFiltersController.toggleFavorite(favoriteRow.favPath, favoriteRow.favIsArchive)
                                    }

                                    QLoggButton {
                                        text: favoriteRow.favIsArchive ? qsTr("Extract & open") : qsTr("Open in tab")
                                        variant: "secondary"
                                        compact: true
                                        enabled: favoriteRow.favExists
                                        Accessible.name: qsTr("Open favorite %1").arg(favoriteRow.favName)
                                        onClicked: PredefinedFiltersController.openOrExtract(favoriteRow.favPath)
                                    }
                                }
                            }
                        }
                    }
                }

                // Section 3: Compressed Archives & Staged Spools
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: DesignTokens.space12

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: DesignTokens.space12

                        SectionHeader {
                            Layout.fillWidth: true
                            text: qsTr("Compressed Archives & Staged Spools")
                            elide: Text.ElideRight
                        }

                        QLoggButton {
                            text: qsTr("Refresh")
                            variant: "outlined"
                            compact: true
                            Accessible.name: qsTr("Rescan the archive staging cache")
                            onClicked: PredefinedFiltersController.refreshStagedArchives()
                        }

                        QLoggButton {
                            text: qsTr("Clear unlocked cache")
                            variant: "tonal"
                            compact: true
                            Accessible.name: qsTr("Delete unlocked staged archives from the cache")
                            onClicked: root.clearCache()
                        }
                    }

                    // Cache usage readout and bar
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: DesignTokens.space8

                            Text {
                                Layout.fillWidth: true
                                text: qsTr("$XDG_CACHE_HOME/qlogg/extracted/")
                                font.family: DesignTokens.fontMono
                                font.pixelSize: DesignTokens.fontSizeMonoSm
                                color: DesignTokens.textSecondary
                                elide: Text.ElideMiddle
                            }

                            Text {
                                text: qsTr("%1 / %2 used").arg(PredefinedFiltersController.usedText).arg(PredefinedFiltersController.quotaText)
                                font.family: DesignTokens.fontMono
                                font.pixelSize: DesignTokens.fontSizeMonoSm
                                font.weight: Font.Medium
                                color: root.cacheRatio >= 0.9 ? DesignTokens.severityWarn : DesignTokens.textPrimary
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 8
                            radius: 4
                            color: DesignTokens.surfaceHighest

                            Accessible.role: Accessible.ProgressBar
                            Accessible.name: qsTr("Archive cache usage %1 of %2").arg(PredefinedFiltersController.usedText).arg(PredefinedFiltersController.quotaText)

                            Rectangle {
                                width: Math.max(root.cacheRatio > 0 ? 4 : 0, parent.width * root.cacheRatio)
                                height: parent.height
                                radius: 4
                                color: root.cacheRatio >= 0.9 ? DesignTokens.severityWarn : DesignTokens.secondary
                            }
                        }
                    }

                    QLoggCard {
                        Layout.fillWidth: true
                        cardPadding: 0
                        clip: true

                        EmptyRow {
                            visible: root.stagedArchives.length === 0
                            text: qsTr("No staged archives or stdin spools. Open a .gz, .bz2, .xz, .zst, .zip, or .tar.* file to stage it here.")
                        }

                        Repeater {
                            model: root.stagedArchives

                            delegate: Item {
                                id: archiveRow

                                required property var modelData
                                required property int index
                                readonly property string originalName: archiveRow.modelData && archiveRow.modelData.originalName !== undefined && archiveRow.modelData.originalName !== null ? String(archiveRow.modelData.originalName) : ""
                                readonly property string sourcePath: archiveRow.modelData && archiveRow.modelData.sourcePath !== undefined && archiveRow.modelData.sourcePath !== null ? String(archiveRow.modelData.sourcePath) : ""
                                readonly property string sizeText: archiveRow.modelData && archiveRow.modelData.sizeText !== undefined && archiveRow.modelData.sizeText !== null ? String(archiveRow.modelData.sizeText) : ""
                                readonly property bool locked: archiveRow.modelData ? Boolean(archiveRow.modelData.locked) : false
                                readonly property bool complete: archiveRow.modelData ? Boolean(archiveRow.modelData.isComplete) : true
                                readonly property bool truncated: archiveRow.modelData ? Boolean(archiveRow.modelData.truncated) : false
                                readonly property bool favorite: archiveRow.modelData ? Boolean(archiveRow.modelData.isFavorite) : false
                                readonly property string targetPath: root.archivePath(archiveRow.modelData)

                                Layout.fillWidth: true
                                implicitHeight: 62

                                Accessible.role: Accessible.ListItem
                                Accessible.name: archiveRow.locked ? qsTr("%1, %2 uncompressed, locked by an open tab").arg(archiveRow.originalName).arg(archiveRow.sizeText) : qsTr("%1, %2 uncompressed, unlocked").arg(archiveRow.originalName).arg(archiveRow.sizeText)

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    height: 1
                                    visible: archiveRow.index > 0
                                    color: DesignTokens.outline
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: DesignTokens.space20
                                    anchors.rightMargin: DesignTokens.space20
                                    spacing: DesignTokens.space12

                                    Item {
                                        Layout.preferredWidth: 20
                                        Layout.preferredHeight: 20

                                        Image {
                                            id: archIconImg

                                            anchors.fill: parent
                                            source: "qrc:/qt/qml/QLogg/Ui/assets/icons/archive.svg"
                                            sourceSize: Qt.size(20, 20)
                                            visible: false
                                            Accessible.ignored: true
                                        }

                                        MultiEffect {
                                            anchors.fill: archIconImg
                                            source: archIconImg
                                            colorization: 1.0
                                            colorizationColor: DesignTokens.secondary
                                            Accessible.ignored: true
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: DesignTokens.space8

                                            Text {
                                                Layout.fillWidth: true
                                                text: archiveRow.originalName.length > 0 ? archiveRow.originalName : qsTr("(unnamed staging entry)")
                                                font.family: DesignTokens.fontUi
                                                font.pixelSize: DesignTokens.fontSizeTitleMd
                                                font.weight: Font.DemiBold
                                                color: DesignTokens.textPrimary
                                                elide: Text.ElideMiddle
                                                Accessible.ignored: true
                                            }

                                            QLoggChip {
                                                pill: true
                                                tone: archiveRow.locked ? "success" : "neutral"
                                                text: archiveRow.locked ? qsTr("Locked (open tab)") : qsTr("Unlocked")
                                            }

                                            QLoggChip {
                                                visible: archiveRow.truncated
                                                pill: true
                                                tone: "warn"
                                                text: qsTr("Truncated")
                                            }

                                            QLoggChip {
                                                visible: !archiveRow.complete
                                                pill: true
                                                tone: "info"
                                                text: qsTr("Incomplete")
                                            }
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: archiveRow.sourcePath.length > 0 ? qsTr("meta.json · %1 uncompressed · %2").arg(archiveRow.sizeText).arg(archiveRow.sourcePath) : qsTr("meta.json · %1 uncompressed").arg(archiveRow.sizeText)
                                            font.family: DesignTokens.fontMono
                                            font.pixelSize: DesignTokens.fontSizeMonoSm
                                            color: DesignTokens.textSecondary
                                            elide: Text.ElideMiddle
                                            Accessible.ignored: true
                                        }
                                    }

                                    QLoggButton {
                                        text: archiveRow.favorite ? qsTr("Pinned") : qsTr("Pin")
                                        variant: "ghost"
                                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/star-filled.svg"
                                        hasIconTint: archiveRow.favorite
                                        iconTint: DesignTokens.primary
                                        compact: true
                                        enabled: archiveRow.targetPath.length > 0
                                        Accessible.role: Accessible.CheckBox
                                        Accessible.checkable: true
                                        Accessible.checked: archiveRow.favorite
                                        Accessible.name: qsTr("Favorite %1").arg(archiveRow.originalName)
                                        onClicked: PredefinedFiltersController.toggleFavorite(archiveRow.targetPath, true)
                                    }

                                    QLoggButton {
                                        text: archiveRow.locked ? qsTr("Focus tab") : qsTr("Extract & open")
                                        variant: "secondary"
                                        compact: true
                                        enabled: archiveRow.targetPath.length > 0
                                        Accessible.name: archiveRow.locked ? qsTr("Focus the open tab for %1").arg(archiveRow.originalName) : qsTr("Open %1").arg(archiveRow.originalName)
                                        onClicked: PredefinedFiltersController.openOrExtract(archiveRow.targetPath)
                                    }
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Archive reserve: ≥ 512 MiB free · 4 GiB/entry cap · 200:1 info banner · locked staging directories are never evicted")
                        font.family: DesignTokens.fontUi
                        font.pixelSize: 11
                        color: DesignTokens.textSecondary
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }

    Dialog {
        id: deleteFilterDialog

        title: qsTr("Delete Filter")
        modal: true
        anchors.centerIn: Overlay.overlay
        padding: DesignTokens.space20
        width: 400

        background: Rectangle {
            radius: DesignTokens.radiusLg
            color: DesignTokens.surfaceLowest
            border.width: 1
            border.color: DesignTokens.outline
        }

        header: Item {
            implicitHeight: delTitle.implicitHeight + DesignTokens.space24

            Text {
                id: delTitle

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: DesignTokens.space20
                anchors.rightMargin: DesignTokens.space20
                anchors.bottomMargin: DesignTokens.space8
                text: deleteFilterDialog.title
                font.family: DesignTokens.fontDisplay
                font.pixelSize: DesignTokens.fontSizeTitleLg
                font.weight: DesignTokens.fontWeightTitle
                color: DesignTokens.textPrimary
            }
        }

        onAccepted: {
            if (root.pendingDeleteId.length > 0) {
                PredefinedFiltersController.deleteFilter(root.pendingDeleteId);
            }
            root.pendingDeleteId = "";
            root.pendingDeleteName = "";
        }
        onRejected: {
            root.pendingDeleteId = "";
            root.pendingDeleteName = "";
        }

        ColumnLayout {
            width: parent.width
            spacing: DesignTokens.space16

            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeBody
                color: DesignTokens.textPrimary
                text: qsTr("Delete the predefined filter “%1”?").arg(root.pendingDeleteName)
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: DesignTokens.space8

                Item {
                    Layout.fillWidth: true
                }

                QLoggButton {
                    text: qsTr("Cancel")
                    variant: "outlined"
                    onClicked: deleteFilterDialog.reject()
                }

                QLoggButton {
                    text: qsTr("Delete")
                    variant: "danger"
                    onClicked: deleteFilterDialog.accept()
                }
            }
        }
    }
}
