// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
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

        // Tab strip
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            color: DesignTokens.surfaceLow
            visible: ApplicationController.tabCount > 0

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: DesignTokens.outline
            }

            ListView {
                id: tabStrip

                anchors.fill: parent
                orientation: ListView.Horizontal
                clip: true
                model: ApplicationController.tabs

                delegate: Rectangle {
                    id: tabItem

                    required property var modelData
                    required property int index
                    readonly property bool isActive: index === ApplicationController.activeTabIndex

                    width: Math.min(240, Math.max(120, tabLabel.implicitWidth + 52))
                    height: tabStrip.height
                    color: tabItem.isActive ? DesignTokens.surface : (tabMouse.containsMouse ? DesignTokens.surfaceHigh : DesignTokens.surfaceLow)

                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: 2
                        color: DesignTokens.secondary
                        visible: tabItem.isActive
                    }

                    Rectangle {
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 1
                        color: DesignTokens.outline
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space8
                        anchors.rightMargin: DesignTokens.space4
                        spacing: DesignTokens.space4

                        Text {
                            id: tabLabel

                            Layout.fillWidth: true
                            text: tabItem.modelData ? tabItem.modelData.displayName : ""
                            elide: Text.ElideMiddle
                            font.family: DesignTokens.fontUi
                            font.pixelSize: DesignTokens.fontSizeLabel
                            font.weight: tabItem.isActive ? Font.DemiBold : Font.Normal
                            color: tabItem.isActive ? DesignTokens.textPrimary : DesignTokens.textSecondary
                            verticalAlignment: Text.AlignVCenter
                        }

                        ToolButton {
                            Layout.preferredWidth: 22
                            Layout.preferredHeight: 22
                            Accessible.name: qsTr("Close tab %1").arg(tabItem.modelData ? tabItem.modelData.displayName : "")
                            onClicked: ApplicationController.closeTab(tabItem.index)

                            Image {
                                id: tabCloseIcon

                                anchors.centerIn: parent
                                width: 14
                                height: 14
                                source: "qrc:/qt/qml/QLogg/Ui/assets/icons/close.svg"
                                sourceSize: Qt.size(14, 14)
                                visible: false
                                Accessible.ignored: true
                            }

                            MultiEffect {
                                anchors.fill: tabCloseIcon
                                source: tabCloseIcon
                                colorization: 1.0
                                colorizationColor: DesignTokens.textSecondary
                                Accessible.ignored: true
                            }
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
        }

        // Toolbar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            color: DesignTokens.surfaceBase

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
                anchors.rightMargin: DesignTokens.space8
                spacing: DesignTokens.space8

                Button {
                    text: qsTr("Open")
                    flat: true
                    Accessible.name: qsTr("Open log file")
                    onClicked: openDialog.open()
                }

                Button {
                    text: qsTr("Follow tail")
                    checkable: true
                    checked: root.activeTab ? root.activeTab.followTail : false
                    enabled: root.activeTab !== null
                    flat: true
                    Accessible.name: qsTr("Toggle follow tail")
                    onClicked: {
                        if (root.activeTab) {
                            root.activeTab.followTail = checked;
                        }
                    }
                }

                Button {
                    id: bookmarksButton

                    text: qsTr("Bookmarks")
                    enabled: root.activeTab !== null
                    flat: true
                    Accessible.name: qsTr("Open bookmarks popup")
                    onClicked: bookmarksPopup.open()
                }

                Button {
                    text: qsTr("Wrap")
                    checkable: true
                    checked: root.activeTab ? root.activeTab.wrapLines : false
                    enabled: root.activeTab !== null
                    flat: true
                    Accessible.name: qsTr("Toggle soft line wrapping")
                    onClicked: {
                        if (root.activeTab) {
                            root.activeTab.wrapLines = checked;
                        }
                    }
                }

                Button {
                    id: highlighterButton

                    readonly property string setName: ApplicationController.activeHighlighterName

                    text: highlighterButton.setName.length > 0 ? qsTr("Highlighter: %1").arg(highlighterButton.setName) : qsTr("Highlighter: Off")
                    flat: true
                    Accessible.role: Accessible.ButtonMenu
                    Accessible.name: highlighterButton.setName.length > 0 ? qsTr("Highlighter rule set: %1").arg(highlighterButton.setName) : qsTr("Highlighter disabled")
                    onClicked: highlighterMenu.open()

                    Menu {
                        id: highlighterMenu

                        y: highlighterButton.height

                        MenuItem {
                            text: qsTr("None (disabled)")
                            checkable: true
                            checked: ApplicationController.activeHighlighterIndex < 0
                            onTriggered: ApplicationController.setActiveHighlighterIndex(-1)
                        }

                        MenuSeparator {}

                        Repeater {
                            model: ApplicationController.highlighterSetNames

                            delegate: MenuItem {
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

                        MenuItem {
                            text: qsTr("Configure highlighters…")
                            onTriggered: ApplicationController.setActiveScreen(1)
                        }
                    }
                }

                Item {
                    Layout.fillWidth: true
                }

                Label {
                    visible: root.activeTab !== null
                    text: root.activeTab ? root.activeTab.encodingName : ""
                    font.family: DesignTokens.fontUi
                    font.pixelSize: DesignTokens.fontSizeLabel
                    color: DesignTokens.textSecondary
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

            ColumnLayout {
                anchors.centerIn: parent
                spacing: DesignTokens.space16

                Text {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("QLogg")
                    font.family: DesignTokens.fontDisplay
                    font.pixelSize: 32
                    font.weight: Font.Bold
                    color: DesignTokens.textPrimary
                }

                Text {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Open a log file or drop one here to inspect up to 4 GiB read-only.")
                    font.family: DesignTokens.fontUi
                    font.pixelSize: DesignTokens.fontSizeBody
                    color: DesignTokens.textSecondary
                }

                Button {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Open Log File…")
                    highlighted: true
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

            // Upper pane: full log viewport + 24px match overview bar
            Item {
                SplitView.fillWidth: true
                SplitView.preferredHeight: Math.max(180, splitView.height * 0.65)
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
                        monoFontSizePx: DesignTokens.fontSizeMono
                        backgroundColor: DesignTokens.surface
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

                        Layout.fillHeight: true
                        Layout.preferredWidth: DesignTokens.overviewBarWidth
                        tabController: root.activeTab
                        topLine: mainViewport.topLine
                        totalLines: mainViewport.totalLines
                        visibleLineCount: Math.max(1, Math.floor(mainViewport.height / 20))
                        barBackgroundColor: DesignTokens.surfaceLow
                        matchColor: DesignTokens.secondary
                        bookmarkColor: DesignTokens.primary
                        viewportBorderColor: DesignTokens.textPrimary
                        outlineColor: DesignTokens.outline
                        onJumpLineRequested: function (line) {
                            mainViewport.jumpToLine(line);
                        }
                    }
                }
            }

            // Lower pane: Search bar + filtered results viewport
            ColumnLayout {
                SplitView.fillWidth: true
                SplitView.fillHeight: true
                SplitView.minimumHeight: 120
                spacing: 0

                // Search bar
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 42
                    color: DesignTokens.surfaceBase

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

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space8
                        anchors.rightMargin: DesignTokens.space8
                        spacing: DesignTokens.space8

                        TextField {
                            id: searchField

                            Layout.fillWidth: true
                            Layout.minimumWidth: 160
                            placeholderText: qsTr("Search pattern (Enter to run)…")
                            font.family: DesignTokens.fontMono
                            font.pixelSize: DesignTokens.fontSizeLabel
                            text: root.activeTab ? root.activeTab.search.pattern : ""
                            enabled: root.activeTab !== null
                            Accessible.name: qsTr("Search query")
                            onTextEdited: {
                                if (root.activeTab) {
                                    root.activeTab.search.pattern = text;
                                }
                            }
                            onAccepted: {
                                if (root.activeTab) {
                                    root.activeTab.search.pattern = text;
                                    root.activeTab.search.runSearch();
                                }
                            }
                        }

                        Button {
                            text: ".*"
                            checkable: true
                            checked: root.activeTab ? root.activeTab.search.isRegex : false
                            enabled: root.activeTab !== null
                            flat: true
                            Accessible.name: qsTr("Regular expression mode")
                            onClicked: {
                                if (root.activeTab) {
                                    root.activeTab.search.isRegex = checked;
                                }
                            }
                        }

                        Button {
                            text: "Aa"
                            checkable: true
                            checked: root.activeTab ? root.activeTab.search.caseSensitive : false
                            enabled: root.activeTab !== null
                            flat: true
                            Accessible.name: qsTr("Case sensitive mode")
                            onClicked: {
                                if (root.activeTab) {
                                    root.activeTab.search.caseSensitive = checked;
                                }
                            }
                        }

                        Button {
                            text: "!"
                            checkable: true
                            checked: root.activeTab ? root.activeTab.search.invertMatch : false
                            enabled: root.activeTab !== null
                            flat: true
                            Accessible.name: qsTr("Invert match (NOT)")
                            onClicked: {
                                if (root.activeTab) {
                                    root.activeTab.search.invertMatch = checked;
                                }
                            }
                        }

                        Button {
                            text: qsTr("OR")
                            enabled: root.activeTab !== null && searchField.text.length > 0
                            flat: true
                            Accessible.name: qsTr("Combine OR query")
                            onClicked: orCombineDialog.open()
                        }

                        Button {
                            text: root.activeTab && root.activeTab.search.isSearching ? qsTr("Cancel") : qsTr("Find")
                            enabled: root.activeTab !== null
                            highlighted: !(root.activeTab && root.activeTab.search.isSearching)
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

                        Label {
                            visible: root.activeTab !== null
                            text: root.activeTab ? qsTr("%1 matches (%2 ms)").arg(root.activeTab.search.matchCount).arg(Math.round(root.activeTab.search.elapsedMs)) : ""
                            font.family: DesignTokens.fontMono
                            font.pixelSize: 11
                            color: DesignTokens.textSecondary
                        }

                        Button {
                            text: qsTr("Send to Scratchpad")
                            enabled: root.activeTab !== null
                            flat: true
                            Accessible.name: qsTr("Send selection or focused line to Scratchpad")
                            onClicked: root.sendCurrentToScratchpad()
                        }

                        Button {
                            text: qsTr("Export")
                            enabled: root.activeTab !== null && root.activeTab.search.matchCount > 0
                            flat: true
                            Accessible.name: qsTr("Export matches to file")
                            onClicked: exportDialog.open()
                        }
                    }
                }

                // Inline search error readout
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 24
                    color: DesignTokens.bannerErrorBg
                    visible: root.activeTab !== null && root.activeTab.search.errorMessage.length > 0

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space12
                        anchors.rightMargin: DesignTokens.space12
                        text: root.activeTab ? root.activeTab.search.errorMessage : ""
                        font.family: DesignTokens.fontUi
                        font.pixelSize: 11
                        color: DesignTokens.bannerErrorFg
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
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
                    monoFontSizePx: DesignTokens.fontSizeMono
                    backgroundColor: DesignTokens.surfaceLow
                    textColor: DesignTokens.textPrimary
                    secondaryTextColor: DesignTokens.textSecondary
                    gutterBgColor: DesignTokens.surfaceBase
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

        x: bookmarksButton.x
        y: bookmarksButton.y + bookmarksButton.height + 40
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
        onAccepted: ApplicationController.openFiles(selectedFiles)
    }

    FileDialog {
        id: exportDialog

        title: qsTr("Export Search Matches")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("Log Files (*.log *.txt)"), qsTr("All Files (*)")]
        onAccepted: {
            if (root.activeTab) {
                root.activeTab.search.exportMatches(selectedFile);
            }
        }
    }

    FolderDialog {
        id: folderPortalDialog

        title: qsTr("Grant Parent Folder Access for Log Rotation")
        onAccepted: {
            if (root.activeTab) {
                root.activeTab.requestParentFolderPortalAccess(selectedFolder);
            }
        }
    }

    Dialog {
        id: portalConfirmDialog

        property string confirmPath: ""

        title: qsTr("Confirm Log Rotation Target")
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: 420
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

        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("Watch rotated inodes at:\n%1").arg(portalConfirmDialog.confirmPath)
        }
    }

    Dialog {
        id: orCombineDialog

        title: qsTr("Combine OR Pattern")
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: 380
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
            anchors.fill: parent
            spacing: DesignTokens.space8

            TextField {
                id: orInput

                Layout.fillWidth: true
                placeholderText: qsTr("Pattern to OR with current query")
                onAccepted: orCombineDialog.accept()
            }

            CheckBox {
                id: orRegexCheck

                text: qsTr("Treat as regular expression")
            }
        }
    }

    Dialog {
        id: largeCopyDialog

        title: qsTr("Confirm Large Clipboard Copy")
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: 400
        onAccepted: mainViewport.copySelection(true)

        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("The selected text is %1 MiB. Copying more than 8 MiB to the clipboard may spike memory usage. Continue?").arg((root.pendingCopyBytes / (1024 * 1024)).toFixed(1))
        }
    }

    Dialog {
        id: copyLimitDialog

        property double byteCount: 0

        title: qsTr("Selection Exceeds Clipboard Limit")
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok
        width: 400

        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("The selected text is %1 MiB, which exceeds the 32 MiB clipboard ceiling. Use Export matches to write large outputs to a file.").arg((copyLimitDialog.byteCount / (1024 * 1024)).toFixed(1))
        }
    }
}
