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

    property int activeCategory: 0
    property string recordingActionId: ""
    property string shortcutErrorMessage: ""
    property bool copiedBannerVisible: false
    property string cacheClearSummary: ""

    readonly property bool recordingShortcut: root.recordingActionId.length > 0

    readonly property var categories: [
        {
            index: 0,
            title: qsTr("Engine & Performance"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/speed.svg",
            subtitle: qsTr("SIGBUS-free pread() chunk cache, Vectorscan SIMD, and worker pool sizing")
        },
        {
            index: 1,
            title: qsTr("View & Typography"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/typography.svg",
            subtitle: qsTr("Theme palette, monospace log font size, line wrapping, gutter, overview bar, and split ratio")
        },
        {
            index: 2,
            title: qsTr("Encoding & Tail"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/encoding.svg",
            subtitle: qsTr("Fallback ICU character encoding and Flatpak Document Portal polling interval")
        },
        {
            index: 3,
            title: qsTr("Archives & Cache"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/archive.svg",
            subtitle: qsTr("Disk-backed archive extraction and stdin staging directory, cache quota, and cleanup")
        },
        {
            index: 4,
            title: qsTr("Keyboard Shortcuts"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/keyboard.svg",
            subtitle: qsTr("Customize global and viewport shortcuts with live conflict detection")
        },
        {
            index: 5,
            title: qsTr("About & Licenses"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/info.svg",
            subtitle: qsTr("Application metadata, configuration store, third-party notices, and diagnostics")
        }
    ]

    readonly property var perTabCacheOptions: [
        {
            label: qsTr("64 MiB"),
            value: 64
        },
        {
            label: qsTr("128 MiB"),
            value: 128
        },
        {
            label: qsTr("256 MiB"),
            value: 256
        }
    ]

    readonly property var globalCacheOptions: [
        {
            label: qsTr("256 MiB"),
            value: 256
        },
        {
            label: qsTr("512 MiB"),
            value: 512
        },
        {
            label: qsTr("1024 MiB"),
            value: 1024
        },
        {
            label: qsTr("2048 MiB"),
            value: 2048
        }
    ]

    readonly property var vectorscanOptions: [
        {
            label: qsTr("Enabled"),
            value: true
        },
        {
            label: qsTr("Disabled"),
            value: false
        }
    ]

    readonly property var themeOptions: [
        {
            label: qsTr("Dark"),
            value: "dark"
        },
        {
            label: qsTr("Light"),
            value: "light"
        },
        {
            label: qsTr("System"),
            value: "system"
        }
    ]

    readonly property var pollIntervalOptions: [
        {
            label: qsTr("100 ms"),
            value: 100
        },
        {
            label: qsTr("250 ms"),
            value: 250
        },
        {
            label: qsTr("1000 ms"),
            value: 1000
        }
    ]

    readonly property var cacheQuotaOptions: [
        {
            label: qsTr("8 GiB"),
            value: 8
        },
        {
            label: qsTr("16 GiB"),
            value: 16
        },
        {
            label: qsTr("32 GiB"),
            value: 32
        }
    ]

    color: DesignTokens.surface

    function selectCategory(idx) {
        if (idx < 0 || idx >= root.categories.length) {
            return;
        }
        if (idx !== 4) {
            root.recordingActionId = "";
            root.shortcutErrorMessage = "";
        }
        root.activeCategory = idx;
        if (idx === 3) {
            PredefinedFiltersController.refreshStagedArchives();
        }
        if (idx === 5) {
            DiagnosticsReporter.refresh();
        }
    }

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

    function clearArchiveCache() {
        const result = PredefinedFiltersController.clearArchiveCache();
        const removed = result && result.removedBytes !== undefined ? Number(result.removedBytes) : 0;
        const skippedDirs = result && result.skippedLockedDirs !== undefined ? Number(result.skippedLockedDirs) : 0;
        if (skippedDirs > 0) {
            root.cacheClearSummary = qsTr("Removed %1. Skipped %2 locked directory(ies) held by open tabs.").arg(root.formatBytes(removed)).arg(skippedDirs);
        } else {
            root.cacheClearSummary = qsTr("Removed %1 from the archive cache.").arg(root.formatBytes(removed));
        }
    }

    function isStandaloneModifierKey(key) {
        return key === Qt.Key_Control || key === Qt.Key_Shift || key === Qt.Key_Alt || key === Qt.Key_Meta || key === Qt.Key_AltGr || key === Qt.Key_Super_L || key === Qt.Key_Super_R || key === Qt.Key_CapsLock || key === Qt.Key_NumLock || key === Qt.Key_ScrollLock;
    }

    onVisibleChanged: {
        if (!root.visible) {
            root.recordingActionId = "";
            copiedTimer.stop();
            root.copiedBannerVisible = false;
        }
    }

    Component.onCompleted: {
        if (DiagnosticsReporter.reportText.length === 0) {
            DiagnosticsReporter.refresh();
        }
    }

    Connections {
        target: DiagnosticsReporter

        function onCopiedToClipboard() {
            root.copiedBannerVisible = true;
            copiedTimer.restart();
        }
    }

    Timer {
        id: copiedTimer

        interval: 2500
        repeat: false
        onTriggered: root.copiedBannerVisible = false
    }

    // Dedicated keyboard focus target while recording a shortcut
    Item {
        id: shortcutCapture

        focus: root.recordingShortcut
        enabled: root.recordingShortcut

        Keys.onPressed: function (event) {
            if (!root.recordingShortcut) {
                return;
            }
            if (event.key === Qt.Key_Escape && event.modifiers === Qt.NoModifier) {
                root.recordingActionId = "";
                event.accepted = true;
                return;
            }
            if (root.isStandaloneModifierKey(event.key)) {
                event.accepted = true;
                return;
            }
            const formatted = PreferencesController.formatKeyCombination(event.key, event.modifiers);
            if (formatted.length === 0) {
                event.accepted = true;
                return;
            }
            const errorMsg = PreferencesController.recordShortcut(root.recordingActionId, formatted);
            root.shortcutErrorMessage = errorMsg;
            root.recordingActionId = "";
            event.accepted = true;
        }
    }

    component SettingRow: RowLayout {
        id: rowRoot

        property string label: ""
        property string hint: ""
        default property alias control: controlContainer.data

        Layout.fillWidth: true
        spacing: DesignTokens.space16

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Text {
                Layout.fillWidth: true
                text: rowRoot.label
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeBody
                font.weight: Font.Medium
                color: DesignTokens.textPrimary
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                visible: rowRoot.hint.length > 0
                text: rowRoot.hint
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeLabel
                color: DesignTokens.textSecondary
                wrapMode: Text.WordWrap
            }
        }

        RowLayout {
            id: controlContainer

            Layout.alignment: Qt.AlignVCenter
            spacing: DesignTokens.space8
        }
    }

    component MonoBadge: Rectangle {
        id: badgeRoot

        property string text: ""
        property bool highlighted: false

        implicitWidth: badgeText.implicitWidth + DesignTokens.space20
        implicitHeight: Math.max(28, badgeText.implicitHeight + 8)
        radius: DesignTokens.radiusSm
        color: DesignTokens.surfaceLow
        border.width: 1
        border.color: badgeRoot.highlighted ? DesignTokens.primary : DesignTokens.outline

        Text {
            id: badgeText

            anchors.centerIn: parent
            width: Math.min(implicitWidth, badgeRoot.width - DesignTokens.space16)
            text: badgeRoot.text
            font.family: DesignTokens.fontMono
            font.pixelSize: DesignTokens.fontSizeMonoSm
            color: badgeRoot.highlighted ? DesignTokens.primary : DesignTokens.textPrimary
            elide: Text.ElideMiddle
            horizontalAlignment: Text.AlignHCenter
        }
    }

    component SegmentedSelector: Rectangle {
        id: segRoot

        property var options: []
        property var currentValue: null
        property string accessibleGroupName: ""
        signal optionSelected(var value)

        implicitWidth: segRow.implicitWidth + 2
        implicitHeight: 32
        radius: DesignTokens.radiusMd
        color: DesignTokens.surfaceLow
        border.width: 1
        border.color: DesignTokens.outline

        Row {
            id: segRow

            anchors.fill: parent
            anchors.margins: 1
            spacing: 0

            Repeater {
                model: segRoot.options

                delegate: Item {
                    id: segItem

                    required property var modelData
                    required property int index
                    readonly property var optionValue: segItem.modelData ? segItem.modelData.value : null
                    readonly property string optionLabel: segItem.modelData ? String(segItem.modelData.label) : ""
                    readonly property bool isSelected: segRoot.currentValue === segItem.optionValue

                    implicitWidth: Math.max(60, segText.implicitWidth + DesignTokens.space24)
                    height: segRow.height
                    activeFocusOnTab: segRoot.enabled

                    Accessible.role: Accessible.RadioButton
                    Accessible.name: segRoot.accessibleGroupName.length > 0 ? qsTr("%1: %2").arg(segRoot.accessibleGroupName).arg(segItem.optionLabel) : segItem.optionLabel
                    Accessible.checked: segItem.isSelected

                    Keys.onReturnPressed: {
                        if (segRoot.enabled) {
                            segRoot.optionSelected(segItem.optionValue);
                        }
                    }
                    Keys.onEnterPressed: {
                        if (segRoot.enabled) {
                            segRoot.optionSelected(segItem.optionValue);
                        }
                    }
                    Keys.onSpacePressed: {
                        if (segRoot.enabled) {
                            segRoot.optionSelected(segItem.optionValue);
                        }
                    }

                    Rectangle {
                        anchors.fill: parent
                        radius: DesignTokens.radiusMd - 2
                        color: {
                            if (segItem.isSelected) {
                                return segRoot.enabled ? DesignTokens.primary : DesignTokens.surfaceHighest;
                            }
                            if (segRoot.enabled && segMouse.containsMouse) {
                                return DesignTokens.surfaceBase;
                            }
                            return "transparent";
                        }
                        border.width: segItem.activeFocus ? 2 : 0
                        border.color: DesignTokens.secondary
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 1
                        visible: segItem.index > 0 && !segItem.isSelected
                        color: DesignTokens.outline
                    }

                    Text {
                        id: segText

                        anchors.centerIn: parent
                        text: segItem.optionLabel
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        font.weight: segItem.isSelected ? Font.DemiBold : Font.Medium
                        color: {
                            if (!segRoot.enabled) {
                                return DesignTokens.textSecondary;
                            }
                            return segItem.isSelected ? DesignTokens.onPrimary : DesignTokens.textPrimary;
                        }
                        Accessible.ignored: true
                    }

                    MouseArea {
                        id: segMouse

                        anchors.fill: parent
                        enabled: segRoot.enabled
                        hoverEnabled: true
                        cursorShape: segRoot.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: segRoot.optionSelected(segItem.optionValue)
                    }
                }
            }
        }
    }

    component MaterialSwitch: Switch {
        id: switchRoot

        implicitWidth: 44
        implicitHeight: 24
        padding: 0
        hoverEnabled: true

        indicator: Rectangle {
            anchors.fill: parent
            radius: 12
            color: {
                if (!switchRoot.enabled) {
                    return DesignTokens.surfaceBase;
                }
                return switchRoot.checked ? DesignTokens.primary : DesignTokens.surfaceHighest;
            }
            border.width: switchRoot.activeFocus ? 2 : 1
            border.color: {
                if (switchRoot.activeFocus) {
                    return DesignTokens.secondary;
                }
                return switchRoot.checked ? DesignTokens.primary : DesignTokens.outline;
            }

            Rectangle {
                x: switchRoot.checked ? parent.width - width - 3 : 3
                anchors.verticalCenter: parent.verticalCenter
                width: 18
                height: 18
                radius: 9
                color: {
                    if (!switchRoot.enabled) {
                        return DesignTokens.textSecondary;
                    }
                    return switchRoot.checked ? DesignTokens.onPrimary : DesignTokens.textSecondary;
                }

                Behavior on x {
                    enabled: switchRoot.visible

                    NumberAnimation {
                        duration: DesignTokens.motionFast
                    }
                }
            }
        }

        contentItem: Item {
            implicitWidth: 0
            implicitHeight: 0
        }
    }

    component MaterialSlider: Slider {
        id: sliderRoot

        implicitWidth: 168
        implicitHeight: 24

        background: Rectangle {
            x: sliderRoot.leftPadding
            y: sliderRoot.topPadding + sliderRoot.availableHeight / 2 - height / 2
            implicitWidth: 168
            implicitHeight: 4
            width: sliderRoot.availableWidth
            height: implicitHeight
            radius: 2
            color: DesignTokens.surfaceHighest

            Rectangle {
                width: sliderRoot.visualPosition * parent.width
                height: parent.height
                radius: 2
                color: sliderRoot.enabled ? DesignTokens.primary : DesignTokens.outline
            }
        }

        handle: Rectangle {
            x: sliderRoot.leftPadding + sliderRoot.visualPosition * (sliderRoot.availableWidth - width)
            y: sliderRoot.topPadding + sliderRoot.availableHeight / 2 - height / 2
            implicitWidth: 16
            implicitHeight: 16
            radius: 8
            color: {
                if (!sliderRoot.enabled) {
                    return DesignTokens.textSecondary;
                }
                return sliderRoot.pressed ? DesignTokens.primaryContainer : DesignTokens.primary;
            }
            border.width: sliderRoot.activeFocus ? 2 : 0
            border.color: DesignTokens.secondary
        }
    }

    component MetaCell: ColumnLayout {
        id: metaRoot

        property string label: ""
        property string value: ""
        property bool accent: false

        Layout.fillWidth: true
        spacing: DesignTokens.space4

        Text {
            Layout.fillWidth: true
            text: metaRoot.label
            font.family: DesignTokens.fontUi
            font.pixelSize: 11
            color: DesignTokens.textSecondary
        }

        Text {
            Layout.fillWidth: true
            text: metaRoot.value
            font.family: DesignTokens.fontMono
            font.pixelSize: DesignTokens.fontSizeMonoSm
            color: metaRoot.accent ? DesignTokens.secondary : DesignTokens.textPrimary
            elide: Text.ElideMiddle
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Full-width Stitch page header
        QLoggPageHeader {
            Layout.fillWidth: true
            title: qsTr("Preferences & Encoding Settings")
            subtitle: qsTr("Configure pread() chunk cache, Vectorscan SIMD, Material 3 typography, file watching, and keyboard shortcuts.")

            QLoggChip {
                pill: true
                tone: PreferencesController.configReadOnly ? "warn" : "success"
                text: PreferencesController.configReadOnly ? qsTr("Read-only config") : qsTr("Auto-saved")
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // 260 px six-category navigation sidebar (with Stitch icons)
            Rectangle {
                Layout.preferredWidth: 260
                Layout.minimumWidth: 260
                Layout.maximumWidth: 260
                Layout.fillHeight: true
                color: DesignTokens.surfaceLow

                Rectangle {
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.right: parent.right
                    width: 1
                    color: DesignTokens.outline
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: DesignTokens.space16
                    spacing: 6

                    Repeater {
                        model: root.categories

                        delegate: Item {
                            id: categoryItem

                            required property var modelData
                            readonly property int categoryIndex: categoryItem.modelData ? Number(categoryItem.modelData.index) : -1
                            readonly property string categoryTitle: categoryItem.modelData ? String(categoryItem.modelData.title) : ""
                            readonly property string categoryIcon: categoryItem.modelData ? String(categoryItem.modelData.icon) : ""
                            readonly property bool isSelected: root.activeCategory === categoryItem.categoryIndex

                            Layout.fillWidth: true
                            Layout.preferredHeight: 44
                            activeFocusOnTab: true

                            Accessible.role: Accessible.PageTab
                            Accessible.name: categoryItem.categoryTitle
                            Accessible.selected: categoryItem.isSelected

                            Keys.onReturnPressed: root.selectCategory(categoryItem.categoryIndex)
                            Keys.onEnterPressed: root.selectCategory(categoryItem.categoryIndex)
                            Keys.onSpacePressed: root.selectCategory(categoryItem.categoryIndex)

                            Rectangle {
                                anchors.fill: parent
                                radius: DesignTokens.radiusMd
                                color: categoryItem.isSelected ? DesignTokens.surfaceLowest : (categoryMouse.containsMouse ? DesignTokens.surfaceBase : "transparent")
                                border.width: categoryItem.activeFocus ? 2 : (categoryItem.isSelected ? 1 : 0)
                                border.color: categoryItem.isSelected || categoryItem.activeFocus ? DesignTokens.primary : "transparent"
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: DesignTokens.space12
                                anchors.rightMargin: DesignTokens.space12
                                spacing: DesignTokens.space8

                                Item {
                                    Layout.preferredWidth: 18
                                    Layout.preferredHeight: 18

                                    Image {
                                        id: catIconImg

                                        anchors.fill: parent
                                        source: categoryItem.categoryIcon
                                        sourceSize: Qt.size(18, 18)
                                        visible: false
                                        Accessible.ignored: true
                                    }

                                    MultiEffect {
                                        anchors.fill: catIconImg
                                        source: catIconImg
                                        colorization: 1.0
                                        colorizationColor: categoryItem.isSelected ? DesignTokens.primary : DesignTokens.textSecondary
                                        Accessible.ignored: true
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: categoryItem.categoryTitle
                                    font.family: DesignTokens.fontUi
                                    font.pixelSize: DesignTokens.fontSizeBody
                                    font.weight: categoryItem.isSelected ? Font.Medium : Font.Normal
                                    color: categoryItem.isSelected ? DesignTokens.primary : DesignTokens.textSecondary
                                    elide: Text.ElideRight
                                    Accessible.ignored: true
                                }
                            }

                            MouseArea {
                                id: categoryMouse

                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.selectCategory(categoryItem.categoryIndex)
                            }
                        }
                    }

                    Item {
                        Layout.fillHeight: true
                    }
                }
            }

            // Right-hand settings content pane
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                StatusBanner {
                    Layout.fillWidth: true
                    severity: "warn"
                    message: PreferencesController.configWarningMessage
                    dismissible: false
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.margins: DesignTokens.space24
                    spacing: DesignTokens.space16

                    Text {
                        Layout.fillWidth: true
                        Layout.maximumWidth: 920
                        text: root.categories[root.activeCategory].subtitle
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.textSecondary
                        wrapMode: Text.WordWrap
                    }

                    StackLayout {
                        id: categoryStack

                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: root.activeCategory

                        // Panel 0: Engine & Performance
                        Flickable {
                            id: engineFlick

                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: engineFlick.width
                            contentHeight: engineColumn.implicitHeight + DesignTokens.space16
                            boundsBehavior: Flickable.StopAtBounds
                            clip: true

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            ColumnLayout {
                                id: engineColumn

                                width: Math.min(engineFlick.width - DesignTokens.space12, 920)
                                spacing: DesignTokens.space20

                                QLoggCard {
                                    title: qsTr("Search & SIMD Engine")
                                    subtitle: qsTr("Control how QLogg indexes and searches multi-gigabyte files directly from disk.")

                                    SettingRow {
                                        label: qsTr("Per-tab pread() chunk cache")
                                        hint: qsTr("256 KiB random-access LRU blocks; sequential scans bypass cache")

                                        SegmentedSelector {
                                            options: root.perTabCacheOptions
                                            currentValue: PreferencesController.perTabCacheMiB
                                            enabled: !PreferencesController.configReadOnly
                                            accessibleGroupName: qsTr("Per-tab pread chunk cache")
                                            onOptionSelected: function (val) {
                                                PreferencesController.perTabCacheMiB = Number(val);
                                            }
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Global chunk-cache ceiling")
                                        hint: qsTr("Default 512 MiB; cold unpinned background tabs evict first")

                                        SegmentedSelector {
                                            options: root.globalCacheOptions
                                            currentValue: PreferencesController.globalCacheMiB
                                            enabled: !PreferencesController.configReadOnly
                                            accessibleGroupName: qsTr("Global chunk-cache ceiling")
                                            onOptionSelected: function (val) {
                                                PreferencesController.globalCacheMiB = Number(val);
                                            }
                                        }

                                        MonoBadge {
                                            visible: PreferencesController.globalCacheMiB !== 256 && PreferencesController.globalCacheMiB !== 512 && PreferencesController.globalCacheMiB !== 1024 && PreferencesController.globalCacheMiB !== 2048
                                            text: qsTr("%1 MiB").arg(PreferencesController.globalCacheMiB)
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Vectorscan SIMD acceleration")
                                        hint: qsTr("Disable to force libpcre2-8 JIT/interpreter fallback (applies on next search)")

                                        SegmentedSelector {
                                            options: root.vectorscanOptions
                                            currentValue: PreferencesController.enableVectorscan
                                            enabled: !PreferencesController.configReadOnly
                                            accessibleGroupName: qsTr("Vectorscan SIMD acceleration")
                                            onOptionSelected: function (val) {
                                                PreferencesController.enableVectorscan = Boolean(val);
                                            }
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Search worker threads")
                                        hint: qsTr("Auto (0): clamp(cores - 2, 1, 12); configurable up to 16 (applies on next search)")

                                        QLoggButton {
                                            text: qsTr("Auto")
                                            variant: PreferencesController.workerThreads === 0 ? "primary" : "outlined"
                                            compact: true
                                            enabled: !PreferencesController.configReadOnly
                                            Accessible.name: qsTr("Use automatic worker thread count")
                                            onClicked: PreferencesController.workerThreads = 0
                                        }

                                        QLoggButton {
                                            implicitWidth: 32
                                            text: "-"
                                            variant: "outlined"
                                            compact: true
                                            enabled: !PreferencesController.configReadOnly && PreferencesController.workerThreads > 0
                                            Accessible.name: qsTr("Decrease worker threads")
                                            onClicked: PreferencesController.workerThreads = Math.max(0, PreferencesController.workerThreads - 1)
                                        }

                                        MonoBadge {
                                            Layout.minimumWidth: 88
                                            text: PreferencesController.workerThreads === 0 ? qsTr("Auto (%1)").arg(PreferencesController.effectiveWorkerThreads) : qsTr("%1").arg(PreferencesController.workerThreads)
                                        }

                                        QLoggButton {
                                            implicitWidth: 32
                                            text: "+"
                                            variant: "outlined"
                                            compact: true
                                            enabled: !PreferencesController.configReadOnly && PreferencesController.workerThreads < 16
                                            Accessible.name: qsTr("Increase worker threads")
                                            onClicked: PreferencesController.workerThreads = Math.min(16, PreferencesController.workerThreads + 1)
                                        }
                                    }
                                }
                            }
                        }

                        // Panel 1: View & Typography
                        Flickable {
                            id: viewFlick

                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: viewFlick.width
                            contentHeight: viewColumn.implicitHeight + DesignTokens.space16
                            boundsBehavior: Flickable.StopAtBounds
                            clip: true

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            ColumnLayout {
                                id: viewColumn

                                width: Math.min(viewFlick.width - DesignTokens.space12, 920)
                                spacing: DesignTokens.space20

                                QLoggCard {
                                    title: qsTr("Material 3 Theme")
                                    subtitle: qsTr("Switch between dark, light, or system palette immediately.")

                                    SettingRow {
                                        label: qsTr("Color theme")
                                        hint: qsTr("Follows desktop light/dark preference when set to System")

                                        SegmentedSelector {
                                            options: root.themeOptions
                                            currentValue: PreferencesController.theme
                                            enabled: !PreferencesController.configReadOnly
                                            accessibleGroupName: qsTr("Color theme")
                                            onOptionSelected: function (val) {
                                                PreferencesController.theme = String(val);
                                            }
                                        }
                                    }
                                }

                                QLoggCard {
                                    title: qsTr("Viewer Layout & Typography")
                                    subtitle: qsTr("Control monospace sizing, line gutters, overview density bar, and wrapping.")

                                    SettingRow {
                                        label: qsTr("Monospace font size")
                                        hint: qsTr("JetBrains Mono with CJK fallback (9–28 px); live-applied to all tabs")

                                        QLoggButton {
                                            implicitWidth: 32
                                            text: "-"
                                            variant: "outlined"
                                            compact: true
                                            enabled: !PreferencesController.configReadOnly && PreferencesController.monoFontSizePx > 9
                                            Accessible.name: qsTr("Decrease monospace font size")
                                            onClicked: PreferencesController.monoFontSizePx = PreferencesController.monoFontSizePx - 1
                                        }

                                        MaterialSlider {
                                            id: fontSizeSlider

                                            from: 9
                                            to: 28
                                            stepSize: 1
                                            snapMode: Slider.SnapAlways
                                            enabled: !PreferencesController.configReadOnly
                                            Accessible.name: qsTr("Monospace font size in pixels")
                                            onMoved: PreferencesController.monoFontSizePx = Math.round(fontSizeSlider.value)

                                            Binding {
                                                target: fontSizeSlider
                                                property: "value"
                                                value: PreferencesController.monoFontSizePx
                                                when: !fontSizeSlider.pressed
                                                restoreMode: Binding.RestoreNone
                                            }
                                        }

                                        QLoggButton {
                                            implicitWidth: 32
                                            text: "+"
                                            variant: "outlined"
                                            compact: true
                                            enabled: !PreferencesController.configReadOnly && PreferencesController.monoFontSizePx < 28
                                            Accessible.name: qsTr("Increase monospace font size")
                                            onClicked: PreferencesController.monoFontSizePx = PreferencesController.monoFontSizePx + 1
                                        }

                                        MonoBadge {
                                            Layout.minimumWidth: 64
                                            text: qsTr("%1 px").arg(PreferencesController.monoFontSizePx)
                                        }
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        implicitHeight: previewText.implicitHeight + DesignTokens.space16
                                        radius: DesignTokens.radiusSm
                                        color: DesignTokens.surfaceLow
                                        border.width: 1
                                        border.color: DesignTokens.outline

                                        Text {
                                            id: previewText

                                            anchors.fill: parent
                                            anchors.margins: DesignTokens.space8
                                            text: qsTr("2026-12-20T04:15:00Z INFO  [worker-1] Indexed 42,949,672 lines in 84 ms")
                                            font.family: DesignTokens.fontMono
                                            font.pixelSize: PreferencesController.monoFontSizePx
                                            color: DesignTokens.textPrimary
                                            elide: Text.ElideRight
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Soft wrap lines")
                                        hint: qsTr("Visually wrap lines up to 16 KiB; longer lines scroll horizontally")

                                        MaterialSwitch {
                                            id: wrapSwitch

                                            enabled: !PreferencesController.configReadOnly
                                            Accessible.name: qsTr("Enable soft line wrapping")
                                            onToggled: PreferencesController.wrapLines = wrapSwitch.checked

                                            Binding {
                                                target: wrapSwitch
                                                property: "checked"
                                                value: PreferencesController.wrapLines
                                                restoreMode: Binding.RestoreNone
                                            }
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Show line numbers & bookmark gutter")
                                        hint: qsTr("Displays tabular line indices and bookmark indicators beside every log row")

                                        MaterialSwitch {
                                            id: lineNumbersSwitch

                                            enabled: !PreferencesController.configReadOnly
                                            Accessible.name: qsTr("Show line numbers in log gutter")
                                            onToggled: PreferencesController.showLineNumbers = lineNumbersSwitch.checked

                                            Binding {
                                                target: lineNumbersSwitch
                                                property: "checked"
                                                value: PreferencesController.showLineNumbers
                                                restoreMode: Binding.RestoreNone
                                            }
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Show overview match density bar")
                                        hint: qsTr("Renders a clickable vertical map of search hits and bookmarks on the right edge")

                                        MaterialSwitch {
                                            id: overviewBarSwitch

                                            enabled: !PreferencesController.configReadOnly
                                            Accessible.name: qsTr("Show overview match density bar")
                                            onToggled: PreferencesController.showOverviewBar = overviewBarSwitch.checked

                                            Binding {
                                                target: overviewBarSwitch
                                                property: "checked"
                                                value: PreferencesController.showOverviewBar
                                                restoreMode: Binding.RestoreNone
                                            }
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Main / Search split ratio")
                                        hint: qsTr("Height share allocated to the primary log pane (0.15–0.85)")

                                        MaterialSlider {
                                            id: splitRatioSlider

                                            from: 0.15
                                            to: 0.85
                                            stepSize: 0.05
                                            snapMode: Slider.SnapOnRelease
                                            enabled: !PreferencesController.configReadOnly
                                            Accessible.name: qsTr("Main and search split ratio")
                                            onMoved: PreferencesController.splitRatio = Math.round(splitRatioSlider.value * 100) / 100

                                            Binding {
                                                target: splitRatioSlider
                                                property: "value"
                                                value: PreferencesController.splitRatio
                                                when: !splitRatioSlider.pressed
                                                restoreMode: Binding.RestoreNone
                                            }
                                        }

                                        MonoBadge {
                                            Layout.minimumWidth: 64
                                            text: qsTr("%1%").arg(Math.round(PreferencesController.splitRatio * 100))
                                        }
                                    }
                                }
                            }
                        }

                        // Panel 2: Encoding & Tail
                        Flickable {
                            id: encodingFlick

                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: encodingFlick.width
                            contentHeight: encodingColumn.implicitHeight + DesignTokens.space16
                            boundsBehavior: Flickable.StopAtBounds
                            clip: true

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            ColumnLayout {
                                id: encodingColumn

                                width: Math.min(encodingFlick.width - DesignTokens.space12, 920)
                                spacing: DesignTokens.space20

                                QLoggCard {
                                    title: qsTr("Character Encoding & Tail Polling")
                                    subtitle: qsTr("Automatic charset fallback rules and Flatpak Document Portal polling.")

                                    SettingRow {
                                        label: qsTr("Default fallback encoding")
                                        hint: qsTr("Applied when BOM, UTF-8 validation, and uchardet detection are inconclusive")

                                        ComboBox {
                                            id: encodingCombo

                                            implicitWidth: 180
                                            implicitHeight: 34
                                            enabled: !PreferencesController.configReadOnly
                                            model: PreferencesController.availableEncodings
                                            Accessible.name: qsTr("Default fallback text encoding")
                                            onActivated: function (idx) {
                                                if (idx >= 0 && idx < PreferencesController.availableEncodings.length) {
                                                    PreferencesController.defaultFallbackEncoding = PreferencesController.availableEncodings[idx];
                                                }
                                            }

                                            Binding {
                                                target: encodingCombo
                                                property: "currentIndex"
                                                value: Math.max(0, PreferencesController.availableEncodings.indexOf(PreferencesController.defaultFallbackEncoding))
                                                restoreMode: Binding.RestoreNone
                                            }

                                            background: Rectangle {
                                                radius: DesignTokens.radiusMd
                                                color: encodingCombo.enabled ? DesignTokens.surfaceLowest : DesignTokens.surfaceBase
                                                border.width: encodingCombo.activeFocus ? 2 : 1
                                                border.color: encodingCombo.activeFocus ? DesignTokens.primary : DesignTokens.outline
                                            }

                                            contentItem: Text {
                                                leftPadding: DesignTokens.space12
                                                rightPadding: DesignTokens.space24
                                                text: encodingCombo.displayText
                                                font.family: DesignTokens.fontMono
                                                font.pixelSize: DesignTokens.fontSizeMonoSm
                                                color: encodingCombo.enabled ? DesignTokens.textPrimary : DesignTokens.textSecondary
                                                verticalAlignment: Text.AlignVCenter
                                                elide: Text.ElideRight
                                            }

                                            delegate: ItemDelegate {
                                                id: encDelegate

                                                required property string modelData
                                                required property int index

                                                width: encodingCombo.width
                                                height: 32
                                                highlighted: encodingCombo.highlightedIndex === encDelegate.index

                                                background: Rectangle {
                                                    color: encDelegate.highlighted ? DesignTokens.surfaceHigh : (encodingCombo.currentIndex === encDelegate.index ? DesignTokens.surfaceLow : DesignTokens.surfaceLowest)
                                                }

                                                contentItem: Text {
                                                    text: encDelegate.modelData
                                                    font.family: DesignTokens.fontMono
                                                    font.pixelSize: DesignTokens.fontSizeMonoSm
                                                    font.weight: encodingCombo.currentIndex === encDelegate.index ? Font.DemiBold : Font.Normal
                                                    color: encodingCombo.currentIndex === encDelegate.index ? DesignTokens.primary : DesignTokens.textPrimary
                                                    verticalAlignment: Text.AlignVCenter
                                                    elide: Text.ElideRight
                                                }
                                            }

                                            popup: Popup {
                                                id: encodingPopup

                                                y: encodingCombo.height + 4
                                                width: encodingCombo.width
                                                implicitHeight: encodingListView.implicitHeight + 4
                                                padding: 2

                                                background: Rectangle {
                                                    radius: DesignTokens.radiusMd
                                                    color: DesignTokens.surfaceLowest
                                                    border.width: 1
                                                    border.color: DesignTokens.outline
                                                }

                                                contentItem: ListView {
                                                    id: encodingListView

                                                    clip: true
                                                    implicitHeight: Math.min(260, encodingListView.contentHeight)
                                                    model: encodingPopup.visible ? encodingCombo.delegateModel : null
                                                    currentIndex: encodingCombo.highlightedIndex

                                                    ScrollIndicator.vertical: ScrollIndicator {}
                                                }
                                            }
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Portal FUSE polling interval")
                                        hint: qsTr("Used for Flatpak Document Portal mounts without inotify and EMFILE/ENOSPC fallback")

                                        SegmentedSelector {
                                            options: root.pollIntervalOptions
                                            currentValue: PreferencesController.pollIntervalMs
                                            enabled: !PreferencesController.configReadOnly
                                            accessibleGroupName: qsTr("Portal FUSE polling interval")
                                            onOptionSelected: function (val) {
                                                PreferencesController.pollIntervalMs = Number(val);
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Panel 3: Archives & Cache
                        Flickable {
                            id: archivesFlick

                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: archivesFlick.width
                            contentHeight: archivesColumn.implicitHeight + DesignTokens.space16
                            boundsBehavior: Flickable.StopAtBounds
                            clip: true

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            ColumnLayout {
                                id: archivesColumn

                                width: Math.min(archivesFlick.width - DesignTokens.space12, 920)
                                spacing: DesignTokens.space20

                                QLoggCard {
                                    title: qsTr("Compressed Archive Staging")
                                    subtitle: qsTr("Stream .gz, .zip, .zst, .xz, and .bz2 log bundles seamlessly into disk-backed storage.")

                                    SettingRow {
                                        label: qsTr("Extraction & stdin staging directory")
                                        hint: qsTr("Disk-backed ($XDG_CACHE_HOME/qlogg/extracted/, never RAM-backed /tmp tmpfs); 512 MiB free reserve enforced")

                                        MonoBadge {
                                            Layout.maximumWidth: 360
                                            text: PreferencesController.stagingDirectoryPath.length > 0 ? PreferencesController.stagingDirectoryPath : "$XDG_CACHE_HOME/qlogg/extracted/"
                                            Accessible.role: Accessible.StaticText
                                            Accessible.name: qsTr("Staging directory path: %1").arg(PreferencesController.stagingDirectoryPath)
                                        }
                                    }

                                    SettingRow {
                                        label: qsTr("Total archive cache quota")
                                        hint: qsTr("Per-extraction flock() protects open tabs from mtime-LRU eviction")

                                        SegmentedSelector {
                                            options: root.cacheQuotaOptions
                                            currentValue: PreferencesController.cacheQuotaGiB
                                            enabled: !PreferencesController.configReadOnly
                                            accessibleGroupName: qsTr("Total archive cache quota")
                                            onOptionSelected: function (val) {
                                                PreferencesController.cacheQuotaGiB = Number(val);
                                            }
                                        }
                                    }

                                    // Stitch in-panel cache usage + Clear cache row (D5)
                                    Rectangle {
                                        Layout.fillWidth: true
                                        implicitHeight: cacheRowLayout.implicitHeight + DesignTokens.space24
                                        radius: DesignTokens.radiusMd
                                        color: DesignTokens.surfaceLow
                                        border.width: 1
                                        border.color: DesignTokens.outline

                                        RowLayout {
                                            id: cacheRowLayout

                                            anchors.fill: parent
                                            anchors.margins: DesignTokens.space12
                                            spacing: DesignTokens.space16

                                            ColumnLayout {
                                                Layout.fillWidth: true
                                                spacing: 2

                                                Text {
                                                    Layout.fillWidth: true
                                                    text: qsTr("Current cache usage: %1 / %2").arg(PredefinedFiltersController.usedText).arg(PredefinedFiltersController.quotaText)
                                                    font.family: DesignTokens.fontMono
                                                    font.pixelSize: DesignTokens.fontSizeMonoSm
                                                    font.weight: Font.Medium
                                                    color: DesignTokens.textPrimary
                                                }

                                                Text {
                                                    Layout.fillWidth: true
                                                    text: root.cacheClearSummary.length > 0 ? root.cacheClearSummary : qsTr("%1 staged archive(s) cached on disk").arg(PredefinedFiltersController.stagedArchives.length)
                                                    font.family: DesignTokens.fontUi
                                                    font.pixelSize: DesignTokens.fontSizeLabel
                                                    color: DesignTokens.textSecondary
                                                }
                                            }

                                            QLoggButton {
                                                text: qsTr("Clear unlocked cache")
                                                variant: "tonal"
                                                compact: true
                                                Accessible.name: qsTr("Clear unlocked archive cache")
                                                onClicked: root.clearArchiveCache()
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Panel 4: Keyboard Shortcuts
                        Flickable {
                            id: shortcutsFlick

                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: shortcutsFlick.width
                            contentHeight: shortcutsColumn.implicitHeight + DesignTokens.space16
                            boundsBehavior: Flickable.StopAtBounds
                            clip: true

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            ColumnLayout {
                                id: shortcutsColumn

                                width: Math.min(shortcutsFlick.width - DesignTokens.space12, 920)
                                spacing: DesignTokens.space12

                                StatusBanner {
                                    Layout.fillWidth: true
                                    severity: "error"
                                    message: root.shortcutErrorMessage
                                    dismissible: true
                                    onDismissed: root.shortcutErrorMessage = ""
                                }

                                StatusBanner {
                                    Layout.fillWidth: true
                                    severity: "info"
                                    message: root.recordingShortcut ? qsTr("Recording shortcut — press the desired key combination, or press Escape to cancel.") : ""
                                    dismissible: false
                                }

                                QLoggCard {
                                    title: qsTr("Keyboard Shortcuts")
                                    subtitle: qsTr("Click any keybinding to record a new shortcut. Duplicate assignments are blocked inline.")

                                    headerTrailing: QLoggButton {
                                        text: qsTr("Restore defaults")
                                        variant: "outlined"
                                        compact: true
                                        enabled: !PreferencesController.configReadOnly
                                        Accessible.name: qsTr("Restore default keyboard shortcuts")
                                        onClicked: {
                                            root.recordingActionId = "";
                                            root.shortcutErrorMessage = "";
                                            PreferencesController.restoreDefaultShortcuts();
                                        }
                                    }

                                    Repeater {
                                        model: PreferencesController.shortcutEntries

                                        delegate: Rectangle {
                                            id: shortcutRow

                                            required property var modelData
                                            required property int index

                                            readonly property string actionId: shortcutRow.modelData ? String(shortcutRow.modelData.actionId) : ""
                                            readonly property string actionLabel: shortcutRow.modelData ? String(shortcutRow.modelData.label) : ""
                                            readonly property string currentSeq: shortcutRow.modelData ? String(shortcutRow.modelData.sequence) : ""
                                            readonly property string defaultSeq: shortcutRow.modelData ? String(shortcutRow.modelData.defaultSequence) : ""
                                            readonly property bool isRecording: root.recordingActionId === shortcutRow.actionId

                                            Layout.fillWidth: true
                                            implicitHeight: 46
                                            radius: DesignTokens.radiusSm
                                            color: shortcutRow.isRecording ? DesignTokens.surfaceVariant : "transparent"

                                            Rectangle {
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                height: 1
                                                visible: shortcutRow.index > 0
                                                color: DesignTokens.outline
                                            }

                                            RowLayout {
                                                anchors.fill: parent
                                                anchors.leftMargin: DesignTokens.space8
                                                anchors.rightMargin: DesignTokens.space4
                                                spacing: DesignTokens.space12

                                                ColumnLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 2

                                                    Text {
                                                        Layout.fillWidth: true
                                                        text: shortcutRow.actionLabel
                                                        font.family: DesignTokens.fontUi
                                                        font.pixelSize: DesignTokens.fontSizeBody
                                                        font.weight: Font.Medium
                                                        color: DesignTokens.textPrimary
                                                        elide: Text.ElideRight
                                                    }

                                                    Text {
                                                        Layout.fillWidth: true
                                                        visible: shortcutRow.currentSeq !== shortcutRow.defaultSeq
                                                        text: qsTr("Default: %1").arg(shortcutRow.defaultSeq)
                                                        font.family: DesignTokens.fontUi
                                                        font.pixelSize: 11
                                                        color: DesignTokens.textSecondary
                                                        elide: Text.ElideRight
                                                    }
                                                }

                                                // Stitch clickable monospace keycap recorder button
                                                QLoggButton {
                                                    Layout.minimumWidth: 132
                                                    text: {
                                                        if (shortcutRow.isRecording) {
                                                            return qsTr("Press keys…");
                                                        }
                                                        return shortcutRow.currentSeq.length > 0 ? shortcutRow.currentSeq : qsTr("Unassigned");
                                                    }
                                                    variant: shortcutRow.isRecording ? "primary" : "outlined"
                                                    iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/edit.svg"
                                                    trailingIcon: true
                                                    monospace: true
                                                    compact: true
                                                    enabled: !PreferencesController.configReadOnly
                                                    Accessible.name: shortcutRow.isRecording ? qsTr("Cancel recording shortcut for %1").arg(shortcutRow.actionLabel) : qsTr("Record shortcut for %1").arg(shortcutRow.actionLabel)
                                                    onClicked: {
                                                        if (shortcutRow.isRecording) {
                                                            root.recordingActionId = "";
                                                        } else {
                                                            root.shortcutErrorMessage = "";
                                                            root.recordingActionId = shortcutRow.actionId;
                                                            shortcutCapture.forceActiveFocus();
                                                        }
                                                    }
                                                }

                                                QLoggIconButton {
                                                    iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/delete.svg"
                                                    iconSize: 16
                                                    destructiveHover: true
                                                    enabled: !PreferencesController.configReadOnly && shortcutRow.currentSeq.length > 0
                                                    Accessible.name: qsTr("Remove shortcut for %1").arg(shortcutRow.actionLabel)
                                                    onClicked: {
                                                        if (shortcutRow.isRecording) {
                                                            root.recordingActionId = "";
                                                        }
                                                        root.shortcutErrorMessage = "";
                                                        PreferencesController.removeShortcut(shortcutRow.actionId);
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Panel 5: About & Licenses
                        Flickable {
                            id: aboutFlick

                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: aboutFlick.width
                            contentHeight: aboutColumn.implicitHeight + DesignTokens.space16
                            boundsBehavior: Flickable.StopAtBounds
                            clip: true

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            ColumnLayout {
                                id: aboutColumn

                                width: Math.min(aboutFlick.width - DesignTokens.space12, 920)
                                spacing: DesignTokens.space20

                                // Branded QLogg About card + 2x2 metadata grid (Stitch layout)
                                QLoggCard {
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: DesignTokens.space16

                                        Rectangle {
                                            Layout.preferredWidth: 48
                                            Layout.preferredHeight: 48
                                            radius: DesignTokens.radiusMd
                                            color: DesignTokens.primary

                                            Text {
                                                anchors.centerIn: parent
                                                text: "Q"
                                                font.family: DesignTokens.fontDisplay
                                                font.pixelSize: 22
                                                font.weight: Font.Bold
                                                color: DesignTokens.onPrimary
                                            }
                                        }

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 2

                                            Text {
                                                Layout.fillWidth: true
                                                text: qsTr("QLogg")
                                                font.family: DesignTokens.fontDisplay
                                                font.pixelSize: DesignTokens.fontSizeTitleLg
                                                font.weight: DesignTokens.fontWeightTitle
                                                color: DesignTokens.textPrimary
                                            }

                                            Text {
                                                Layout.fillWidth: true
                                                text: qsTr("High-performance Qt 6.8 LTS QML Material 3 log explorer for multi-gigabyte files.")
                                                font.family: DesignTokens.fontUi
                                                font.pixelSize: DesignTokens.fontSizeLabel
                                                color: DesignTokens.textSecondary
                                                wrapMode: Text.WordWrap
                                            }
                                        }

                                        QLoggChip {
                                            pill: true
                                            tone: "neutral"
                                            monospace: true
                                            text: qsTr("v%1").arg(PreferencesController.appVersion)
                                        }
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        implicitHeight: metaGrid.implicitHeight + DesignTokens.space32
                                        radius: DesignTokens.radiusMd
                                        color: DesignTokens.surfaceLow
                                        border.width: 1
                                        border.color: DesignTokens.outline

                                        GridLayout {
                                            id: metaGrid

                                            anchors.fill: parent
                                            anchors.margins: DesignTokens.space16
                                            columns: 2
                                            columnSpacing: DesignTokens.space24
                                            rowSpacing: DesignTokens.space12

                                            MetaCell {
                                                label: qsTr("Runtime & UI")
                                                value: qsTr("Qt 6.8 · QML Quick Controls")
                                            }

                                            MetaCell {
                                                label: qsTr("Project License")
                                                value: PreferencesController.licenseId
                                            }

                                            MetaCell {
                                                label: qsTr("Application ID")
                                                value: PreferencesController.appId
                                                accent: true
                                            }

                                            MetaCell {
                                                label: qsTr("Config Store")
                                                value: qsTr("config.json (schema v%1)").arg(PreferencesController.configSchemaVersion)
                                            }
                                        }
                                    }
                                }

                                QLoggCard {
                                    title: qsTr("Third-Party Notices (THIRD_PARTY_NOTICES.md)")
                                    subtitle: qsTr("Scroll to inspect license texts, upstream versions, and source attributions.")

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 220
                                        radius: DesignTokens.radiusSm
                                        color: DesignTokens.surfaceLow
                                        border.width: 1
                                        border.color: DesignTokens.outline

                                        Flickable {
                                            id: noticesFlick

                                            anchors.fill: parent
                                            anchors.margins: DesignTokens.space8
                                            contentWidth: noticesFlick.width
                                            contentHeight: noticesEdit.implicitHeight
                                            boundsBehavior: Flickable.StopAtBounds
                                            clip: true

                                            ScrollBar.vertical: ScrollBar {
                                                policy: ScrollBar.AsNeeded
                                            }

                                            TextEdit {
                                                id: noticesEdit

                                                width: noticesFlick.width - DesignTokens.space16
                                                readOnly: true
                                                selectByMouse: true
                                                wrapMode: TextEdit.Wrap
                                                text: PreferencesController.thirdPartyNoticesText
                                                font.family: DesignTokens.fontMono
                                                font.pixelSize: DesignTokens.fontSizeMonoSm
                                                color: DesignTokens.textPrimary
                                                selectionColor: DesignTokens.secondary
                                                selectedTextColor: DesignTokens.onSecondary
                                                Accessible.name: qsTr("Third-party license notices")
                                            }
                                        }
                                    }
                                }

                                QLoggCard {
                                    title: qsTr("Diagnostics")
                                    subtitle: DiagnosticsReporter.summaryText

                                    headerTrailing: RowLayout {
                                        spacing: DesignTokens.space8

                                        QLoggButton {
                                            text: qsTr("Refresh")
                                            variant: "outlined"
                                            compact: true
                                            Accessible.name: qsTr("Refresh diagnostics report")
                                            onClicked: DiagnosticsReporter.refresh()
                                        }

                                        QLoggButton {
                                            text: qsTr("Copy diagnostics report")
                                            variant: "primary"
                                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/copy.svg"
                                            compact: true
                                            Accessible.name: qsTr("Copy diagnostics report to clipboard")
                                            onClicked: DiagnosticsReporter.copyToClipboard()
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        visible: root.copiedBannerVisible
                                        text: qsTr("Diagnostics report copied to clipboard.")
                                        font.family: DesignTokens.fontUi
                                        font.pixelSize: DesignTokens.fontSizeLabel
                                        font.weight: Font.Medium
                                        color: DesignTokens.successContainerFg
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 220
                                        radius: DesignTokens.radiusSm
                                        color: DesignTokens.surfaceLow
                                        border.width: 1
                                        border.color: DesignTokens.outline

                                        Flickable {
                                            id: diagnosticsFlick

                                            anchors.fill: parent
                                            anchors.margins: DesignTokens.space8
                                            contentWidth: diagnosticsFlick.width
                                            contentHeight: diagnosticsEdit.implicitHeight
                                            boundsBehavior: Flickable.StopAtBounds
                                            clip: true

                                            ScrollBar.vertical: ScrollBar {
                                                policy: ScrollBar.AsNeeded
                                            }

                                            TextEdit {
                                                id: diagnosticsEdit

                                                width: diagnosticsFlick.width - DesignTokens.space16
                                                readOnly: true
                                                selectByMouse: true
                                                wrapMode: TextEdit.Wrap
                                                text: DiagnosticsReporter.reportText
                                                font.family: DesignTokens.fontMono
                                                font.pixelSize: DesignTokens.fontSizeMonoSm
                                                color: DesignTokens.textPrimary
                                                selectionColor: DesignTokens.secondary
                                                selectedTextColor: DesignTokens.onSecondary
                                                Accessible.name: qsTr("Diagnostics report output")
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Isolated bottom reset action bar (Stitch layout)
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: DesignTokens.outline
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: DesignTokens.space16

                        Text {
                            Layout.fillWidth: true
                            text: PreferencesController.configFilePath.length > 0 ? qsTr("Settings are stored in %1").arg(PreferencesController.configFilePath) : qsTr("Settings are stored in config.json")
                            font.family: DesignTokens.fontMono
                            font.pixelSize: 11
                            color: DesignTokens.textSecondary
                            elide: Text.ElideMiddle
                        }

                        QLoggButton {
                            text: qsTr("Reset to defaults")
                            variant: "danger"
                            compact: true
                            enabled: !PreferencesController.configReadOnly
                            Accessible.name: qsTr("Reset all preferences to default values")
                            onClicked: {
                                root.recordingActionId = "";
                                root.shortcutErrorMessage = "";
                                PreferencesController.resetAllToDefaults();
                            }
                        }
                    }
                }
            }
        }
    }
}
