// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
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

    component ActionButton: Button {
        id: btnRoot

        property bool primary: false

        implicitHeight: 30
        implicitWidth: Math.max(56, btnLabel.implicitWidth + DesignTokens.space24)
        leftPadding: DesignTokens.space12
        rightPadding: DesignTokens.space12
        hoverEnabled: true

        background: Rectangle {
            radius: DesignTokens.radiusSm
            color: {
                if (!btnRoot.enabled) {
                    return DesignTokens.surfaceBase;
                }
                if (btnRoot.primary) {
                    return btnRoot.down ? DesignTokens.secondary : DesignTokens.primary;
                }
                if (btnRoot.down) {
                    return DesignTokens.surfaceHighest;
                }
                return btnRoot.hovered ? DesignTokens.surfaceHigh : DesignTokens.surface;
            }
            border.width: btnRoot.activeFocus ? 2 : 1
            border.color: {
                if (btnRoot.activeFocus) {
                    return DesignTokens.secondary;
                }
                if (!btnRoot.enabled) {
                    return DesignTokens.outline;
                }
                return btnRoot.primary ? DesignTokens.primary : DesignTokens.outline;
            }
        }

        contentItem: Text {
            id: btnLabel

            text: btnRoot.text
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            font.weight: Font.Medium
            color: {
                if (!btnRoot.enabled) {
                    return DesignTokens.textSecondary;
                }
                return btnRoot.primary ? DesignTokens.onPrimary : DesignTokens.textPrimary;
            }
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    component FieldInput: TextField {
        id: fieldRoot

        implicitHeight: 32
        leftPadding: DesignTokens.space12
        rightPadding: DesignTokens.space12
        selectByMouse: true
        font.family: DesignTokens.fontUi
        font.pixelSize: DesignTokens.fontSizeBody
        color: DesignTokens.textPrimary
        placeholderTextColor: DesignTokens.textSecondary
        selectionColor: DesignTokens.secondary
        selectedTextColor: DesignTokens.onSecondary

        background: Rectangle {
            radius: DesignTokens.radiusSm
            color: DesignTokens.surface
            border.width: fieldRoot.activeFocus ? 2 : 1
            border.color: fieldRoot.activeFocus ? DesignTokens.secondary : DesignTokens.outline
        }
    }

    component Badge: Rectangle {
        id: badgeRoot

        property string text: ""
        property color fg: DesignTokens.textSecondary
        property color bg: DesignTokens.surfaceHigh

        implicitWidth: badgeLabel.implicitWidth + DesignTokens.space12
        implicitHeight: 20
        radius: DesignTokens.radiusPill
        color: badgeRoot.bg
        Accessible.role: Accessible.StaticText
        Accessible.name: badgeRoot.text

        Text {
            id: badgeLabel

            anchors.centerIn: parent
            text: badgeRoot.text
            font.family: DesignTokens.fontUi
            font.pixelSize: 11
            font.weight: Font.Medium
            color: badgeRoot.fg
            Accessible.ignored: true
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
            color: checkRoot.checked ? DesignTokens.secondary : DesignTokens.surface
            border.width: checkRoot.activeFocus ? 2 : 1
            border.color: checkRoot.activeFocus ? DesignTokens.primary : (checkRoot.checked ? DesignTokens.secondary : DesignTokens.outline)

            Text {
                anchors.centerIn: parent
                visible: checkRoot.checked
                text: "✓"
                font.family: DesignTokens.fontUi
                font.pixelSize: 11
                font.weight: Font.Bold
                color: DesignTokens.onSecondary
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
        font.pixelSize: DesignTokens.fontSizeHeadline
        font.weight: DesignTokens.fontWeightHeadline
        color: DesignTokens.textPrimary
        Accessible.role: Accessible.StaticText
        Accessible.name: sectionHeaderRoot.text
    }

    component EmptyRow: Text {
        Layout.fillWidth: true
        Layout.margins: DesignTokens.space16
        font.family: DesignTokens.fontUi
        font.pixelSize: DesignTokens.fontSizeBody
        color: DesignTokens.textSecondary
        wrapMode: Text.WordWrap
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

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
                spacing: DesignTokens.space20

                // Header: title, search box, New Filter
                RowLayout {
                    Layout.fillWidth: true
                    spacing: DesignTokens.space12

                    Text {
                        id: screenHeading

                        Layout.fillWidth: true
                        text: qsTr("Predefined Filters & Archives")
                        font.family: DesignTokens.fontDisplay
                        font.pixelSize: DesignTokens.fontSizeDisplay
                        font.weight: DesignTokens.fontWeightDisplay
                        color: DesignTokens.textPrimary
                        elide: Text.ElideRight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: screenHeading.text
                    }

                    TextField {
                        id: searchField

                        Layout.preferredWidth: 280
                        implicitHeight: 34
                        leftPadding: DesignTokens.space16
                        rightPadding: DesignTokens.space16
                        placeholderText: qsTr("Search filter cards…")
                        selectByMouse: true
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeBody
                        color: DesignTokens.textPrimary
                        placeholderTextColor: DesignTokens.textSecondary
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Search predefined filters")
                        Component.onCompleted: searchField.text = PredefinedFiltersController.searchQuery
                        onTextEdited: PredefinedFiltersController.searchQuery = searchField.text

                        background: Rectangle {
                            radius: DesignTokens.radiusPill
                            color: DesignTokens.surfaceLow
                            border.width: searchField.activeFocus ? 2 : 1
                            border.color: searchField.activeFocus ? DesignTokens.secondary : DesignTokens.outline
                        }
                    }

                    ActionButton {
                        text: root.newFilterFormVisible ? qsTr("Close Form") : qsTr("+ New Filter")
                        primary: !root.newFilterFormVisible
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

                // New Filter creation form
                Rectangle {
                    Layout.fillWidth: true
                    visible: root.newFilterFormVisible
                    implicitHeight: formColumn.implicitHeight + DesignTokens.space32
                    radius: DesignTokens.radiusMd
                    color: DesignTokens.surfaceLow
                    border.width: 1
                    border.color: DesignTokens.secondary

                    Accessible.role: Accessible.Form
                    Accessible.name: qsTr("New predefined filter")

                    ColumnLayout {
                        id: formColumn

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: DesignTokens.space16
                        spacing: DesignTokens.space12

                        Text {
                            Layout.fillWidth: true
                            text: qsTr("New Filter")
                            font.family: DesignTokens.fontDisplay
                            font.pixelSize: DesignTokens.fontSizeTitle
                            font.weight: DesignTokens.fontWeightTitle
                            color: DesignTokens.textPrimary
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: DesignTokens.space12

                            FieldInput {
                                id: newFilterName

                                Layout.preferredWidth: 240
                                placeholderText: qsTr("Filter name")
                                maximumLength: 80
                                Accessible.name: qsTr("New filter name")
                                onAccepted: newFilterPattern.forceActiveFocus()
                            }

                            FieldInput {
                                id: newFilterPattern

                                Layout.fillWidth: true
                                placeholderText: newFilterRegex.checked ? qsTr("Regular expression (libpcre2-8)") : qsTr("Literal substring")
                                font.family: DesignTokens.fontMono
                                font.pixelSize: DesignTokens.fontSizeLabel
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

                            ActionButton {
                                text: qsTr("Cancel")
                                Accessible.name: qsTr("Cancel creating a filter")
                                onClicked: root.newFilterFormVisible = false
                            }

                            ActionButton {
                                id: createButton

                                text: qsTr("Create Filter")
                                primary: true
                                enabled: newFilterName.text.trim().length > 0 && newFilterPattern.text.length > 0
                                Accessible.name: qsTr("Create the predefined filter")
                                onClicked: root.submitNewFilter()
                            }
                        }
                    }
                }

                // Responsive 3-column predefined regex filter cards
                GridLayout {
                    Layout.fillWidth: true
                    columns: root.cardColumns
                    columnSpacing: DesignTokens.space12
                    rowSpacing: DesignTokens.space12

                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("Predefined regex filter cards")

                    Repeater {
                        model: root.filters

                        delegate: Rectangle {
                            id: card

                            required property var modelData
                            readonly property string filterId: card.modelData ? String(card.modelData.id) : ""
                            readonly property string filterName: card.modelData ? String(card.modelData.name) : ""
                            readonly property string filterPattern: card.modelData ? String(card.modelData.pattern) : ""
                            readonly property bool filterIsRegex: card.modelData ? Boolean(card.modelData.isRegex) : false
                            readonly property bool filterCaseSensitive: card.modelData ? Boolean(card.modelData.caseSensitive) : false

                            Layout.fillWidth: true
                            Layout.preferredWidth: 100
                            Layout.alignment: Qt.AlignTop
                            implicitHeight: cardColumn.implicitHeight + 28
                            radius: DesignTokens.radiusMd
                            color: DesignTokens.surfaceLow
                            border.width: 1
                            border.color: DesignTokens.outline

                            Accessible.role: Accessible.ListItem
                            Accessible.name: qsTr("%1: %2").arg(card.filterName).arg(card.filterPattern)

                            ColumnLayout {
                                id: cardColumn

                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 14
                                spacing: DesignTokens.space8

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Text {
                                        Layout.fillWidth: true
                                        text: card.filterName
                                        font.family: DesignTokens.fontDisplay
                                        font.pixelSize: DesignTokens.fontSizeTitle
                                        font.weight: DesignTokens.fontWeightTitle
                                        color: DesignTokens.textPrimary
                                        elide: Text.ElideRight
                                        Accessible.ignored: true
                                    }

                                    Badge {
                                        text: card.filterIsRegex ? qsTr("regex") : qsTr("literal")
                                    }

                                    Badge {
                                        visible: card.filterCaseSensitive
                                        text: "Aa"
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 30
                                    radius: DesignTokens.radiusSm
                                    color: DesignTokens.surface
                                    border.width: 1
                                    border.color: DesignTokens.outline

                                    Text {
                                        anchors.fill: parent
                                        anchors.leftMargin: DesignTokens.space8
                                        anchors.rightMargin: DesignTokens.space8
                                        text: card.filterPattern
                                        font.family: DesignTokens.fontMono
                                        font.pixelSize: DesignTokens.fontSizeLabel
                                        color: DesignTokens.secondary
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                        Accessible.ignored: true
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.topMargin: DesignTokens.space4
                                    spacing: 6

                                    ActionButton {
                                        text: qsTr("Combine OR")
                                        enabled: root.hasActiveTab
                                        Accessible.name: qsTr("Combine %1 with the active search using OR").arg(card.filterName)
                                        onClicked: PredefinedFiltersController.combineOrWithActiveTab(card.filterId)
                                    }

                                    ActionButton {
                                        text: qsTr("Apply filter")
                                        primary: true
                                        enabled: root.hasActiveTab
                                        Accessible.name: qsTr("Apply %1 to the active tab").arg(card.filterName)
                                        onClicked: PredefinedFiltersController.applyToActiveTab(card.filterId)
                                    }

                                    Item {
                                        Layout.fillWidth: true
                                    }

                                    ActionButton {
                                        text: qsTr("Delete")
                                        Accessible.name: qsTr("Delete filter %1").arg(card.filterName)
                                        onClicked: {
                                            root.pendingDeleteId = card.filterId;
                                            root.pendingDeleteName = card.filterName;
                                            deleteFilterDialog.open();
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: root.filters.length === 0
                    text: PredefinedFiltersController.searchQuery.length > 0 ? qsTr("No filters match “%1”.").arg(PredefinedFiltersController.searchQuery) : qsTr("No predefined filters. Click “+ New Filter” to create one.")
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

                // Pinned favorites
                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: DesignTokens.space8
                    spacing: DesignTokens.space12

                    SectionHeader {
                        Layout.fillWidth: true
                        text: qsTr("Pinned Favorites")
                    }

                    ActionButton {
                        id: pinActiveButton

                        readonly property string activePath: root.hasActiveTab ? ApplicationController.activeTab.filePath : ""
                        readonly property bool activePinned: root.isPathFavorited(pinActiveButton.activePath, root.favorites)

                        text: pinActiveButton.activePinned ? qsTr("Unpin Active Tab") : qsTr("Pin Active Tab")
                        enabled: pinActiveButton.activePath.length > 0
                        Accessible.name: pinActiveButton.activePinned ? qsTr("Unpin the active log tab from favorites") : qsTr("Pin the active log tab to favorites")
                        onClicked: PredefinedFiltersController.toggleFavorite(pinActiveButton.activePath, false)
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: favoritesColumn.implicitHeight
                    radius: DesignTokens.radiusMd
                    color: DesignTokens.surfaceLow
                    border.width: 1
                    border.color: DesignTokens.outline

                    ColumnLayout {
                        id: favoritesColumn

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        spacing: 0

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
                                implicitHeight: 48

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
                                    anchors.leftMargin: 14
                                    anchors.rightMargin: 14
                                    spacing: DesignTokens.space12

                                    Text {
                                        Layout.maximumWidth: 260
                                        text: favoriteRow.favName.length > 0 ? favoriteRow.favName : favoriteRow.favPath
                                        font.family: DesignTokens.fontUi
                                        font.pixelSize: DesignTokens.fontSizeBody
                                        font.weight: Font.DemiBold
                                        color: DesignTokens.textPrimary
                                        elide: Text.ElideMiddle
                                        Accessible.ignored: true
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: favoriteRow.favPath
                                        font.family: DesignTokens.fontMono
                                        font.pixelSize: DesignTokens.fontSizeLabel
                                        color: DesignTokens.textSecondary
                                        elide: Text.ElideMiddle
                                        Accessible.ignored: true
                                    }

                                    Badge {
                                        visible: favoriteRow.favIsArchive
                                        text: qsTr("archive")
                                    }

                                    Badge {
                                        visible: !favoriteRow.favExists
                                        text: qsTr("missing")
                                        fg: DesignTokens.bannerWarnFg
                                        bg: DesignTokens.bannerWarnBg
                                    }

                                    ActionButton {
                                        text: qsTr("Open")
                                        enabled: favoriteRow.favExists
                                        Accessible.name: qsTr("Open favorite %1").arg(favoriteRow.favName)
                                        onClicked: PredefinedFiltersController.openOrExtract(favoriteRow.favPath)
                                    }

                                    ActionButton {
                                        text: qsTr("Unpin")
                                        Accessible.name: qsTr("Remove %1 from favorites").arg(favoriteRow.favName)
                                        onClicked: PredefinedFiltersController.toggleFavorite(favoriteRow.favPath, favoriteRow.favIsArchive)
                                    }
                                }
                            }
                        }
                    }
                }

                // Compressed archives & staged spools
                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: DesignTokens.space8
                    spacing: DesignTokens.space12

                    SectionHeader {
                        Layout.fillWidth: true
                        text: qsTr("Compressed Archives & Staged Spools")
                        elide: Text.ElideRight
                    }

                    ActionButton {
                        text: qsTr("Refresh")
                        Accessible.name: qsTr("Rescan the archive staging cache")
                        onClicked: PredefinedFiltersController.refreshStagedArchives()
                    }

                    ActionButton {
                        text: qsTr("Clear Unlocked Cache")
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
                            font.pixelSize: DesignTokens.fontSizeLabel
                            color: DesignTokens.textSecondary
                            elide: Text.ElideMiddle
                        }

                        Text {
                            text: qsTr("%1 / %2 used").arg(PredefinedFiltersController.usedText).arg(PredefinedFiltersController.quotaText)
                            font.family: DesignTokens.fontMono
                            font.pixelSize: DesignTokens.fontSizeLabel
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

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: archivesColumn.implicitHeight
                    radius: DesignTokens.radiusMd
                    color: DesignTokens.surfaceLow
                    border.width: 1
                    border.color: DesignTokens.outline

                    ColumnLayout {
                        id: archivesColumn

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        spacing: 0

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
                                implicitHeight: 56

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
                                    anchors.leftMargin: 14
                                    anchors.rightMargin: 14
                                    spacing: DesignTokens.space12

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
                                                font.pixelSize: DesignTokens.fontSizeBody
                                                font.weight: Font.DemiBold
                                                color: DesignTokens.textPrimary
                                                elide: Text.ElideMiddle
                                                Accessible.ignored: true
                                            }

                                            Badge {
                                                text: archiveRow.locked ? qsTr("Locked (open tab)") : qsTr("Unlocked")
                                                fg: archiveRow.locked ? DesignTokens.liveBadgeFg : DesignTokens.textSecondary
                                                bg: archiveRow.locked ? DesignTokens.liveBadgeBg : DesignTokens.surfaceHigh
                                            }

                                            Badge {
                                                visible: archiveRow.truncated
                                                text: qsTr("Truncated")
                                                fg: DesignTokens.bannerWarnFg
                                                bg: DesignTokens.bannerWarnBg
                                            }

                                            Badge {
                                                visible: !archiveRow.complete
                                                text: qsTr("Incomplete")
                                                fg: DesignTokens.bannerInfoFg
                                                bg: DesignTokens.bannerInfoBg
                                            }
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: archiveRow.sourcePath.length > 0 ? qsTr("meta.json · %1 uncompressed · %2").arg(archiveRow.sizeText).arg(archiveRow.sourcePath) : qsTr("meta.json · %1 uncompressed").arg(archiveRow.sizeText)
                                            font.family: DesignTokens.fontMono
                                            font.pixelSize: DesignTokens.fontSizeLabel
                                            color: DesignTokens.textSecondary
                                            elide: Text.ElideMiddle
                                            Accessible.ignored: true
                                        }
                                    }

                                    ActionButton {
                                        text: archiveRow.favorite ? qsTr("★ Pinned") : qsTr("☆ Pin")
                                        enabled: archiveRow.targetPath.length > 0
                                        Accessible.role: Accessible.CheckBox
                                        Accessible.checkable: true
                                        Accessible.checked: archiveRow.favorite
                                        Accessible.name: qsTr("Favorite %1").arg(archiveRow.originalName)
                                        onClicked: PredefinedFiltersController.toggleFavorite(archiveRow.targetPath, true)
                                    }

                                    ActionButton {
                                        text: archiveRow.locked ? qsTr("Focus Tab") : qsTr("Open")
                                        enabled: archiveRow.targetPath.length > 0
                                        Accessible.name: archiveRow.locked ? qsTr("Focus the open tab for %1").arg(archiveRow.originalName) : qsTr("Open %1").arg(archiveRow.originalName)
                                        onClicked: PredefinedFiltersController.openOrExtract(archiveRow.targetPath)
                                    }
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

    Dialog {
        id: deleteFilterDialog

        title: qsTr("Delete Filter")
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: 380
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

        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("Delete the predefined filter “%1”?").arg(root.pendingDeleteName)
        }
    }
}
