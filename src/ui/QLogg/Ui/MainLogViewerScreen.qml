// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Effects
import QtQuick.Layouts
import QLogg.App

Item {
    id: root

    readonly property LogTabController activeTab: ApplicationController.activeTab
    property double pendingCopyBytes: 0

    function openFileDialog() {
        openDialog.open();
    }

    function focusSearch() {
        searchField.forceActiveFocus();
        searchField.selectAll();
    }

    function sendCurrentToScratchpad() {
        if (!root.activeTab) {
            return;
        }
        let text = "";
        if (resultsViewport.hasSelection) {
            text = resultsViewport.selectionOrCurrentLine();
        } else if (mainViewport.hasSelection) {
            text = mainViewport.selectionOrCurrentLine();
        } else {
            text = resultsViewport.activeFocus ? resultsViewport.selectionOrCurrentLine() : mainViewport.selectionOrCurrentLine();
        }
        if (text.length > 0) {
            ScratchpadPipelineController.sendSelection(text);
        }
    }

    component StyledMenu: Menu {
        id: menuRoot

        background: Rectangle {
            implicitWidth: 200
            radius: DesignTokens.radiusMd
            color: DesignTokens.surfaceLowest
            border.width: 1
            border.color: DesignTokens.outline
        }
    }

    component StyledMenuItem: MenuItem {
        id: itemRoot

        implicitHeight: 34

        background: Rectangle {
            color: itemRoot.highlighted ? DesignTokens.surfaceHigh : "transparent"
            radius: DesignTokens.radiusSm
        }

        contentItem: Text {
            leftPadding: itemRoot.checkable ? 24 : DesignTokens.space8
            rightPadding: DesignTokens.space8
            text: itemRoot.text
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            font.weight: itemRoot.checked ? Font.DemiBold : Font.Normal
            color: itemRoot.checked ? DesignTokens.primary : DesignTokens.textPrimary
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        indicator: Item {
            visible: itemRoot.checkable && itemRoot.checked
            x: DesignTokens.space8
            anchors.verticalCenter: parent.verticalCenter
            width: 14
            height: 14

            Image {
                id: checkImg

                anchors.fill: parent
                source: "qrc:/qt/qml/QLogg/Ui/assets/icons/check.svg"
                sourceSize: Qt.size(14, 14)
                visible: false
                Accessible.ignored: true
            }

            MultiEffect {
                anchors.fill: checkImg
                source: checkImg
                colorization: 1.0
                colorizationColor: DesignTokens.primary
                Accessible.ignored: true
            }
        }
    }

    component StyledDialog: Dialog {
        id: dlgRoot

        modal: true
        anchors.centerIn: Overlay.overlay
        padding: DesignTokens.space20

        background: Rectangle {
            radius: DesignTokens.radiusLg
            color: DesignTokens.surfaceLowest
            border.width: 1
            border.color: DesignTokens.outline
        }

        header: Item {
            implicitHeight: dlgTitle.implicitHeight + DesignTokens.space24

            Text {
                id: dlgTitle

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: DesignTokens.space20
                anchors.rightMargin: DesignTokens.space20
                anchors.bottomMargin: DesignTokens.space8
                text: dlgRoot.title
                font.family: DesignTokens.fontDisplay
                font.pixelSize: DesignTokens.fontSizeTitleLg
                font.weight: DesignTokens.fontWeightTitle
                color: DesignTokens.textPrimary
            }
        }
    }

    Connections {
        target: root.activeTab

        function onFolderPortalDialogRequested() {
            folderPortalDialog.open();
        }

        function onPortalConfirmDialogRequested(path) {
            portalConfirmDialog.confirmPath = path;
            portalConfirmDialog.open();
        }

        function onJumpRequested(zeroBasedLine) {
            mainViewport.jumpToLine(zeroBasedLine);
        }
    }

    Connections {
        target: root.activeTab ? root.activeTab.search : null

        function onNavigateToLineRequested(zeroBasedLine) {
            mainViewport.jumpToLine(zeroBasedLine);
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // File tabs header bar (Stitch top-border crimson active tab + path readout)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            color: DesignTokens.surfaceLow
            visible: ApplicationController.tabCount > 0

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: DesignTokens.outline
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: DesignTokens.space8
                anchors.rightMargin: DesignTokens.space12
                spacing: DesignTokens.space8

                ListView {
                    id: tabStrip

                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    orientation: ListView.Horizontal
                    spacing: DesignTokens.space4
                    clip: true
                    model: ApplicationController.tabs

                    footer: Item {
                        width: 36
                        height: tabStrip.height

                        QLoggIconButton {
                            anchors.centerIn: parent
                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/add.svg"
                            iconSize: 18
                            circular: true
                            Accessible.name: qsTr("Open log file")
                            onClicked: openDialog.open()
                        }
                    }

                    delegate: Rectangle {
                        id: tabItem

                        required property var modelData
                        required property int index
                        readonly property bool isActive: tabItem.index === ApplicationController.activeTabIndex
                        readonly property bool isArchive: tabItem.modelData ? Boolean(tabItem.modelData.isArchive) : false

                        width: Math.min(250, Math.max(128, tabLabel.implicitWidth + 68))
                        height: tabStrip.height - 4
                        y: 4
                        radius: DesignTokens.radiusSm
                        color: tabItem.isActive ? DesignTokens.surfaceLowest : (tabMouse.containsMouse ? DesignTokens.surfaceBase : "transparent")

                        // Square off bottom corners visually so active tab merges into toolbar
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 6
                            color: tabItem.isActive ? DesignTokens.surfaceLowest : "transparent"
                            visible: tabItem.isActive
                        }

                        // Stitch top 2 px primary indicator on active tab
                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: 2
                            color: DesignTokens.primary
                            visible: tabItem.isActive
                        }

                        // Subtle outline for active tab sides
                        Rectangle {
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            width: 1
                            color: DesignTokens.outline
                            visible: tabItem.isActive
                        }

                        Rectangle {
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.right: parent.right
                            width: 1
                            color: DesignTokens.outline
                            visible: tabItem.isActive
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: DesignTokens.space12
                            anchors.rightMargin: DesignTokens.space4
                            spacing: 6

                            Rectangle {
                                visible: tabItem.isActive && !tabItem.isArchive
                                Layout.preferredWidth: 8
                                Layout.preferredHeight: 8
                                radius: 4
                                color: DesignTokens.primary
                                Accessible.ignored: true
                            }

                            Item {
                                visible: tabItem.isArchive
                                Layout.preferredWidth: 15
                                Layout.preferredHeight: 15

                                Image {
                                    id: tabArchIcon

                                    anchors.fill: parent
                                    source: "qrc:/qt/qml/QLogg/Ui/assets/icons/archive.svg"
                                    sourceSize: Qt.size(15, 15)
                                    visible: false
                                    Accessible.ignored: true
                                }

                                MultiEffect {
                                    anchors.fill: tabArchIcon
                                    source: tabArchIcon
                                    colorization: 1.0
                                    colorizationColor: tabItem.isActive ? DesignTokens.primary : DesignTokens.textSecondary
                                    Accessible.ignored: true
                                }
                            }

                            Text {
                                id: tabLabel

                                Layout.fillWidth: true
                                text: tabItem.modelData ? tabItem.modelData.displayName : ""
                                elide: Text.ElideMiddle
                                font.family: DesignTokens.fontUi
                                font.pixelSize: DesignTokens.fontSizeLabel
                                font.weight: tabItem.isActive ? Font.DemiBold : Font.Medium
                                color: tabItem.isActive ? DesignTokens.textPrimary : DesignTokens.textSecondary
                                verticalAlignment: Text.AlignVCenter
                            }

                            QLoggIconButton {
                                Layout.preferredWidth: 22
                                Layout.preferredHeight: 22
                                iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/close.svg"
                                iconSize: 14
                                circular: true
                                Accessible.name: qsTr("Close tab %1").arg(tabItem.modelData ? tabItem.modelData.displayName : "")
                                onClicked: ApplicationController.closeTab(tabItem.index)
                            }
                        }

                        MouseArea {
                            id: tabMouse

                            anchors.fill: parent
                            anchors.rightMargin: 28
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: ApplicationController.activeTabIndex = tabItem.index
                        }
                    }
                }

                // Active file full path readout (right-aligned, Stitch style)
                Text {
                    Layout.maximumWidth: 360
                    visible: root.activeTab !== null
                    text: root.activeTab ? root.activeTab.filePath : ""
                    elide: Text.ElideMiddle
                    font.family: DesignTokens.fontMono
                    font.pixelSize: DesignTokens.fontSizeMonoSm
                    color: DesignTokens.textSecondary
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }

        // Action toolbar (surfaceLowest with styled QLoggButton icons)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 46
            color: DesignTokens.surfaceLowest

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: DesignTokens.outline
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: DesignTokens.space16
                anchors.rightMargin: DesignTokens.space16
                spacing: DesignTokens.space8

                QLoggButton {
                    text: qsTr("Open")
                    variant: "outlined"
                    iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/open.svg"
                    compact: true
                    Accessible.name: qsTr("Open log file")
                    onClicked: openDialog.open()
                }

                QLoggButton {
                    readonly property bool tailOn: root.activeTab ? root.activeTab.followTail : false

                    text: qsTr("Follow tail")
                    variant: tailOn ? "tonal" : "outlined"
                    pill: true
                    checkable: true
                    checked: tailOn
                    active: tailOn
                    enabled: root.activeTab !== null
                    iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/tail.svg"
                    compact: true
                    Accessible.name: qsTr("Toggle follow tail")
                    onClicked: {
                        if (root.activeTab) {
                            root.activeTab.followTail = checked;
                        }
                    }
                }

                QLoggButton {
                    id: bookmarksButton

                    readonly property int bmCount: root.activeTab ? root.activeTab.bookmarks.length : 0

                    text: bookmarksButton.bmCount > 0 ? qsTr("Bookmarks (%1)").arg(bookmarksButton.bmCount) : qsTr("Bookmarks")
                    variant: "ghost"
                    enabled: root.activeTab !== null
                    iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/bookmark-filled.svg"
                    hasIconTint: root.activeTab !== null
                    iconTint: DesignTokens.primary
                    compact: true
                    Accessible.name: qsTr("Open bookmarks popup")
                    onClicked: bookmarksPopup.open()
                }

                QLoggButton {
                    readonly property bool wrapOn: root.activeTab ? root.activeTab.wrapLines : false

                    text: qsTr("Wrap")
                    variant: wrapOn ? "tonal" : "ghost"
                    checkable: true
                    checked: wrapOn
                    active: wrapOn
                    enabled: root.activeTab !== null
                    iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/wrap.svg"
                    compact: true
                    Accessible.name: qsTr("Toggle soft line wrapping")
                    onClicked: {
                        if (root.activeTab) {
                            root.activeTab.wrapLines = checked;
                        }
                    }
                }

                Item {
                    Layout.fillWidth: true
                }

                // Highlighter dropdown (Stitch labeled right-side control)
                RowLayout {
                    spacing: 6

                    Text {
                        text: qsTr("Highlighter:")
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.textSecondary
                    }

                    QLoggButton {
                        id: highlighterButton

                        readonly property string setName: ApplicationController.activeHighlighterName

                        text: highlighterButton.setName.length > 0 ? highlighterButton.setName : qsTr("Off")
                        variant: "outlined"
                        compact: true
                        Accessible.role: Accessible.ButtonMenu
                        Accessible.name: highlighterButton.setName.length > 0 ? qsTr("Highlighter rule set: %1").arg(highlighterButton.setName) : qsTr("Highlighter disabled")
                        onClicked: highlighterMenu.open()

                        StyledMenu {
                            id: highlighterMenu

                            y: highlighterButton.height + 4

                            StyledMenuItem {
                                text: qsTr("None (disabled)")
                                checkable: true
                                checked: ApplicationController.activeHighlighterIndex < 0
                                onTriggered: ApplicationController.setActiveHighlighterIndex(-1)
                            }

                            MenuSeparator {}

                            Repeater {
                                model: ApplicationController.highlighterSetNames

                                delegate: StyledMenuItem {
                                    id: highlighterItem

                                    required property string modelData
                                    required property int index

                                    text: highlighterItem.modelData
                                    checkable: true
                                    checked: highlighterItem.index === ApplicationController.activeHighlighterIndex
                                    onTriggered: ApplicationController.setActiveHighlighterIndex(highlighterItem.index)
                                }
                            }

                            MenuSeparator {}

                            StyledMenuItem {
                                text: qsTr("Configure highlighters…")
                                onTriggered: ApplicationController.setActiveScreen(1)
                            }
                        }
                    }
                }

                // Encoding dropdown (Stitch toolbar mirror of StatusBar slot)
                RowLayout {
                    visible: root.activeTab !== null
                    spacing: 6

                    Text {
                        text: qsTr("Encoding:")
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.textSecondary
                    }

                    QLoggButton {
                        id: encodingToolbarButton

                        text: root.activeTab ? root.activeTab.encodingName : "UTF-8"
                        variant: "outlined"
                        compact: true
                        Accessible.role: Accessible.ButtonMenu
                        Accessible.name: qsTr("Encoding: %1").arg(encodingToolbarButton.text)
                        onClicked: toolbarEncodingMenu.open()

                        StyledMenu {
                            id: toolbarEncodingMenu

                            y: encodingToolbarButton.height + 4

                            Repeater {
                                model: PreferencesController.availableEncodings

                                delegate: StyledMenuItem {
                                    id: encItem

                                    required property string modelData

                                    text: encItem.modelData
                                    checkable: true
                                    checked: root.activeTab !== null && root.activeTab.encodingName === encItem.modelData
                                    onTriggered: {
                                        if (root.activeTab) {
                                            root.activeTab.setEncodingOverride(encItem.modelData);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Non-blocking StatusBanner
        StatusBanner {
            Layout.fillWidth: true
            severity: root.activeTab ? root.activeTab.bannerSeverity : "info"
            message: root.activeTab ? root.activeTab.bannerMessage : ""
            actionText: root.activeTab ? root.activeTab.bannerActionText : ""
            dismissible: root.activeTab ? root.activeTab.bannerDismissible : true
            onActionTriggered: {
                if (root.activeTab) {
                    root.activeTab.handleBannerAction();
                }
            }
            onDismissed: {
                if (root.activeTab) {
                    root.activeTab.dismissBanner();
                }
            }
        }

        // Empty state when no tabs are open
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: DesignTokens.surface
            visible: ApplicationController.tabCount === 0

            QLoggCard {
                anchors.centerIn: parent
                width: Math.min(480, parent.width - 48)
                cardPadding: DesignTokens.space32

                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 56
                    Layout.preferredHeight: 56
                    radius: DesignTokens.radiusMd
                    color: DesignTokens.primary

                    Text {
                        anchors.centerIn: parent
                        text: "Q"
                        font.family: DesignTokens.fontDisplay
                        font.pixelSize: 28
                        font.weight: Font.Bold
                        color: DesignTokens.onPrimary
                    }
                }

                Text {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("QLogg")
                    font.family: DesignTokens.fontDisplay
                    font.pixelSize: 28
                    font.weight: Font.Bold
                    color: DesignTokens.textPrimary
                }

                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: qsTr("Open a log file or drop one here to inspect up to 4 GiB read-only.")
                    font.family: DesignTokens.fontUi
                    font.pixelSize: DesignTokens.fontSizeBody
                    color: DesignTokens.textSecondary
                }

                QLoggButton {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: DesignTokens.space8
                    text: qsTr("Open Log File…")
                    variant: "primary"
                    iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/open.svg"
                    onClicked: openDialog.open()
                }
            }
        }

        // Main Split View (upper LogViewportItem + MatchOverviewBarItem, search bar, lower Search results)
        SplitView {
            id: splitView

            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Vertical
            visible: ApplicationController.tabCount > 0

            handle: Rectangle {
                implicitHeight: 5
                color: SplitHandle.hovered || SplitHandle.pressed ? DesignTokens.surfaceHigh : DesignTokens.surfaceLow

                Rectangle {
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 1
                    color: DesignTokens.outline
                }

                Rectangle {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 1
                    color: DesignTokens.outline
                }

                Rectangle {
                    anchors.centerIn: parent
                    width: 36
                    height: 3
                    radius: 2
                    color: SplitHandle.hovered || SplitHandle.pressed ? DesignTokens.primary : DesignTokens.outline
                }
            }

            // Upper pane: full log viewport + 24px match overview bar
            Item {
                SplitView.fillWidth: true
                SplitView.preferredHeight: Math.max(180, splitView.height * PreferencesController.splitRatio)
                SplitView.minimumHeight: 120

                RowLayout {
                    anchors.fill: parent
                    spacing: 0

                    LogViewportItem {
                        id: mainViewport

                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        tabController: root.activeTab
                        filteredMode: false
                        wrapLines: root.activeTab ? root.activeTab.wrapLines : false
                        showGutter: root.activeTab ? root.activeTab.showGutter : true
                        fontFamily: DesignTokens.fontMono
                        monoFontSizePx: PreferencesController.monoFontSizePx
                        backgroundColor: DesignTokens.surfaceLowest
                        textColor: DesignTokens.textPrimary
                        secondaryTextColor: DesignTokens.textSecondary
                        gutterBgColor: DesignTokens.surfaceLow
                        gutterTextColor: DesignTokens.textSecondary
                        outlineColor: DesignTokens.outline
                        selectionBgColor: DesignTokens.surfaceHighest
                        cursorLineBgColor: DesignTokens.surfaceLow
                        matchHighlightBg: DesignTokens.matchHighlightBg
                        matchHighlightFg: DesignTokens.matchHighlightFg
                        bookmarkColor: DesignTokens.primary
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Primary log viewport")
                        onLargeCopyConfirmationRequested: function (bytes) {
                            root.pendingCopyBytes = bytes;
                            largeCopyDialog.open();
                        }
                        onCopyLimitExceeded: function (bytes) {
                            copyLimitDialog.byteCount = bytes;
                            copyLimitDialog.open();
                        }
                        onUserScrolledUp: {
                            if (root.activeTab && root.activeTab.followTail) {
                                root.activeTab.followTail = false;
                            }
                        }
                        onBookmarkToggleRequested: function (line) {
                            if (root.activeTab) {
                                root.activeTab.toggleBookmark(line);
                            }
                        }
                    }

                    MatchOverviewBarItem {
                        id: overviewBar

                        visible: PreferencesController.showOverviewBar
                        Layout.fillHeight: true
                        Layout.preferredWidth: DesignTokens.overviewBarWidth
                        tabController: root.activeTab
                        topLine: mainViewport.topLine
                        totalLines: mainViewport.totalLines
                        visibleLineCount: Math.max(1, Math.floor(mainViewport.height / 20))
                        barBackgroundColor: DesignTokens.surfaceLow
                        matchColor: DesignTokens.primary
                        bookmarkColor: DesignTokens.secondary
                        viewportBorderColor: DesignTokens.textPrimary
                        outlineColor: DesignTokens.outline
                        onJumpLineRequested: function (line) {
                            mainViewport.jumpToLine(line);
                        }
                    }
                }
            }

            // Lower pane: Search bar + Search results header + filtered results viewport
            ColumnLayout {
                SplitView.fillWidth: true
                SplitView.fillHeight: true
                SplitView.minimumHeight: 140
                spacing: 0

                // Regex search bar (Stitch layout)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 50
                    color: DesignTokens.surfaceLow

                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: 1
                        color: DesignTokens.outline
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space16
                        anchors.rightMargin: DesignTokens.space16
                        spacing: DesignTokens.space8

                        QLoggTextField {
                            id: searchField

                            Layout.fillWidth: true
                            Layout.minimumWidth: 200
                            leadingIcon: "qrc:/qt/qml/QLogg/Ui/assets/icons/search.svg"
                            monospace: true
                            placeholderText: qsTr("Search pattern (Enter to run)…")
                            text: root.activeTab ? root.activeTab.search.pattern : ""
                            enabled: root.activeTab !== null
                            Accessible.name: qsTr("Search query")
                            onTextEdited: {
                                if (root.activeTab) {
                                    root.activeTab.search.pattern = searchField.text;
                                }
                            }
                            onAccepted: {
                                if (root.activeTab) {
                                    root.activeTab.search.pattern = searchField.text;
                                    root.activeTab.search.runSearch();
                                }
                            }
                        }

                        QLoggChip {
                            text: ".*"
                            interactive: true
                            monospace: true
                            tone: "primary"
                            active: root.activeTab ? root.activeTab.search.isRegex : false
                            enabled: root.activeTab !== null
                            Accessible.name: qsTr("Regular expression mode")
                            onClicked: {
                                if (root.activeTab) {
                                    root.activeTab.search.isRegex = !root.activeTab.search.isRegex;
                                }
                            }
                        }

                        QLoggChip {
                            text: "Aa"
                            interactive: true
                            monospace: true
                            tone: "primary"
                            active: root.activeTab ? root.activeTab.search.caseSensitive : false
                            enabled: root.activeTab !== null
                            Accessible.name: qsTr("Case sensitive mode")
                            onClicked: {
                                if (root.activeTab) {
                                    root.activeTab.search.caseSensitive = !root.activeTab.search.caseSensitive;
                                }
                            }
                        }

                        QLoggChip {
                            text: "!"
                            interactive: true
                            monospace: true
                            tone: "primary"
                            active: root.activeTab ? root.activeTab.search.invertMatch : false
                            enabled: root.activeTab !== null
                            Accessible.name: qsTr("Invert match (NOT)")
                            onClicked: {
                                if (root.activeTab) {
                                    root.activeTab.search.invertMatch = !root.activeTab.search.invertMatch;
                                }
                            }
                        }

                        QLoggChip {
                            text: qsTr("OR")
                            interactive: true
                            tone: "secondary"
                            active: false
                            enabled: root.activeTab !== null && searchField.text.length > 0
                            Accessible.name: qsTr("Combine OR query")
                            onClicked: orCombineDialog.open()
                        }

                        QLoggButton {
                            readonly property bool searching: root.activeTab ? root.activeTab.search.isSearching : false

                            text: searching ? qsTr("Cancel") : qsTr("Run search")
                            variant: searching ? "danger" : "primary"
                            enabled: root.activeTab !== null
                            onClicked: {
                                if (!root.activeTab) {
                                    return;
                                }
                                if (root.activeTab.search.isSearching) {
                                    root.activeTab.search.cancelSearch();
                                } else {
                                    root.activeTab.search.pattern = searchField.text;
                                    root.activeTab.search.runSearch();
                                }
                            }
                        }

                        Text {
                            visible: root.activeTab !== null
                            text: root.activeTab ? qsTr("%1 matches · %2 ms").arg(root.activeTab.search.matchCount).arg(Math.round(root.activeTab.search.elapsedMs)) : ""
                            font.family: DesignTokens.fontMono
                            font.pixelSize: DesignTokens.fontSizeMonoSm
                            color: DesignTokens.textSecondary
                        }
                    }
                }

                // Inline search error readout
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 26
                    color: DesignTokens.bannerErrorBg
                    visible: root.activeTab !== null && root.activeTab.search.errorMessage.length > 0

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space16
                        anchors.rightMargin: DesignTokens.space16
                        text: root.activeTab ? root.activeTab.search.errorMessage : ""
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.bannerErrorFg
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                // Search results sub-header bar (Stitch layout)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    color: DesignTokens.surfaceLow

                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: 1
                        color: DesignTokens.outline
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space16
                        anchors.rightMargin: DesignTokens.space12
                        spacing: DesignTokens.space8

                        Text {
                            text: qsTr("Search results")
                            font.family: DesignTokens.fontUi
                            font.pixelSize: DesignTokens.fontSizeTitleMd
                            font.weight: Font.DemiBold
                            color: DesignTokens.textPrimary
                        }

                        QLoggChip {
                            pill: true
                            tone: root.activeTab && root.activeTab.search.matchCount > 0 ? "error" : "neutral"
                            text: root.activeTab ? qsTr("%1 lines").arg(root.activeTab.search.matchCount) : qsTr("0 lines")
                        }

                        Item {
                            Layout.fillWidth: true
                        }

                        QLoggButton {
                            text: qsTr("Send to Scratchpad")
                            variant: "ghost"
                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/scratchpad.svg"
                            hasIconTint: root.activeTab !== null
                            iconTint: DesignTokens.secondary
                            compact: true
                            enabled: root.activeTab !== null
                            Accessible.name: qsTr("Send selection or focused line to Scratchpad")
                            onClicked: root.sendCurrentToScratchpad()
                        }

                        QLoggButton {
                            text: qsTr("Export matches")
                            variant: "ghost"
                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/export.svg"
                            hasIconTint: root.activeTab !== null && root.activeTab.search.matchCount > 0
                            iconTint: DesignTokens.secondary
                            compact: true
                            enabled: root.activeTab !== null && root.activeTab.search.matchCount > 0
                            Accessible.name: qsTr("Export matches to file")
                            onClicked: exportDialog.open()
                        }
                    }
                }

                // Filtered search results viewport
                LogViewportItem {
                    id: resultsViewport

                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    tabController: root.activeTab
                    filteredMode: true
                    wrapLines: false
                    showGutter: true
                    fontFamily: DesignTokens.fontMono
                    monoFontSizePx: PreferencesController.monoFontSizePx
                    backgroundColor: DesignTokens.surfaceLowest
                    textColor: DesignTokens.textPrimary
                    secondaryTextColor: DesignTokens.textSecondary
                    gutterBgColor: DesignTokens.surfaceLow
                    gutterTextColor: DesignTokens.textSecondary
                    outlineColor: DesignTokens.outline
                    selectionBgColor: DesignTokens.surfaceHighest
                    cursorLineBgColor: DesignTokens.surfaceBase
                    matchHighlightBg: DesignTokens.matchHighlightBg
                    matchHighlightFg: DesignTokens.matchHighlightFg
                    bookmarkColor: DesignTokens.primary
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("Search results viewport")
                    onLineActivated: function (zeroBasedLine) {
                        mainViewport.jumpToLine(zeroBasedLine);
                    }
                    onLargeCopyConfirmationRequested: function (bytes) {
                        root.pendingCopyBytes = bytes;
                        largeCopyDialog.open();
                    }
                    onCopyLimitExceeded: function (bytes) {
                        copyLimitDialog.byteCount = bytes;
                        copyLimitDialog.open();
                    }
                }
            }
        }
    }

    BookmarksPopup {
        id: bookmarksPopup

        x: bookmarksButton.x + DesignTokens.space16
        y: bookmarksButton.y + bookmarksButton.height + 46
        bookmarks: root.activeTab ? root.activeTab.bookmarks : []
        onJumpToBookmark: function (line) {
            mainViewport.jumpToLine(line);
        }
        onRemoveBookmark: function (line) {
            if (root.activeTab) {
                root.activeTab.removeBookmark(line);
            }
        }
        onClearAllBookmarks: {
            if (root.activeTab) {
                root.activeTab.clearBookmarks();
            }
        }
    }

    FileDialog {
        id: openDialog

        title: qsTr("Open Log Files")
        fileMode: FileDialog.OpenFiles
        nameFilters: [qsTr("Log & Archive Files (*.log *.txt *.gz *.zst *.xz *.bz2 *.zip *.tar*)"), qsTr("All Files (*)")]
        onAccepted: ApplicationController.openFiles(openDialog.selectedFiles)
    }

    FileDialog {
        id: exportDialog

        title: qsTr("Export Search Matches")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("Log Files (*.log *.txt)"), qsTr("All Files (*)")]
        onAccepted: {
            if (root.activeTab) {
                root.activeTab.search.exportMatches(exportDialog.selectedFile);
            }
        }
    }

    FolderDialog {
        id: folderPortalDialog

        title: qsTr("Grant Parent Folder Access for Log Rotation")
        onAccepted: {
            if (root.activeTab) {
                root.activeTab.requestParentFolderPortalAccess(folderPortalDialog.selectedFolder);
            }
        }
    }

    StyledDialog {
        id: portalConfirmDialog

        property string confirmPath: ""

        title: qsTr("Confirm Log Rotation Target")
        width: 440
        onAccepted: {
            if (root.activeTab) {
                root.activeTab.confirmParentFolderPortalAccess();
            }
        }
        onRejected: {
            if (root.activeTab) {
                root.activeTab.cancelParentFolderPortalAccess();
            }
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
                text: qsTr("Watch rotated inodes at:\n%1").arg(portalConfirmDialog.confirmPath)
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
                    onClicked: portalConfirmDialog.reject()
                }

                QLoggButton {
                    text: qsTr("Confirm")
                    variant: "primary"
                    onClicked: portalConfirmDialog.accept()
                }
            }
        }
    }

    StyledDialog {
        id: orCombineDialog

        title: qsTr("Combine OR Pattern")
        width: 400
        onOpened: {
            orInput.text = "";
            orInput.forceActiveFocus();
        }
        onAccepted: {
            if (root.activeTab) {
                root.activeTab.search.combineOrWith(orInput.text, orRegexCheck.checked);
            }
        }

        ColumnLayout {
            width: parent.width
            spacing: DesignTokens.space12

            QLoggTextField {
                id: orInput

                Layout.fillWidth: true
                monospace: true
                placeholderText: qsTr("Pattern to OR with current query")
                onAccepted: orCombineDialog.accept()
            }

            CheckBox {
                id: orRegexCheck

                text: qsTr("Treat as regular expression")
                contentItem: Text {
                    leftPadding: orRegexCheck.indicator.width + DesignTokens.space8
                    text: orRegexCheck.text
                    font.family: DesignTokens.fontUi
                    font.pixelSize: DesignTokens.fontSizeLabel
                    color: DesignTokens.textPrimary
                    verticalAlignment: Text.AlignVCenter
                }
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
                    onClicked: orCombineDialog.reject()
                }

                QLoggButton {
                    text: qsTr("Combine")
                    variant: "primary"
                    onClicked: orCombineDialog.accept()
                }
            }
        }
    }

    StyledDialog {
        id: largeCopyDialog

        title: qsTr("Confirm Large Clipboard Copy")
        width: 420
        onAccepted: mainViewport.copySelection(true)

        ColumnLayout {
            width: parent.width
            spacing: DesignTokens.space16

            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeBody
                color: DesignTokens.textPrimary
                text: qsTr("The selected text is %1 MiB. Copying more than 8 MiB to the clipboard may spike memory usage. Continue?").arg((root.pendingCopyBytes / (1024 * 1024)).toFixed(1))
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
                    onClicked: largeCopyDialog.reject()
                }

                QLoggButton {
                    text: qsTr("Copy")
                    variant: "primary"
                    onClicked: largeCopyDialog.accept()
                }
            }
        }
    }

    StyledDialog {
        id: copyLimitDialog

        property double byteCount: 0

        title: qsTr("Selection Exceeds Clipboard Limit")
        width: 420

        ColumnLayout {
            width: parent.width
            spacing: DesignTokens.space16

            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeBody
                color: DesignTokens.textPrimary
                text: qsTr("The selected text is %1 MiB, which exceeds the 32 MiB clipboard ceiling. Use Export matches to write large outputs to a file.").arg((copyLimitDialog.byteCount / (1024 * 1024)).toFixed(1))
            }

            RowLayout {
                Layout.fillWidth: true

                Item {
                    Layout.fillWidth: true
                }

                QLoggButton {
                    text: qsTr("OK")
                    variant: "primary"
                    onClicked: copyLimitDialog.accept()
                }
            }
        }
    }
}
