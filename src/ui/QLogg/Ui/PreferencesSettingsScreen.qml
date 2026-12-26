// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QLogg.App

Rectangle {
    id: root

    property int activeCategory: 0
    property string recordingActionId: ""
    property string shortcutErrorMessage: ""
    property bool copiedBannerVisible: false

    readonly property bool recordingShortcut: root.recordingActionId.length > 0

    readonly property var categories: [
        {
            index: 0,
            title: qsTr("Engine & Performance"),
            subtitle: qsTr("SIGBUS-free pread() chunk cache, Vectorscan SIMD, and worker pool sizing")
        },
        {
            index: 1,
            title: qsTr("View & Typography"),
            subtitle: qsTr("Theme palette, monospace log font size, line wrapping, gutter, and split ratio")
        },
        {
            index: 2,
            title: qsTr("Encoding & Tail"),
            subtitle: qsTr("Fallback ICU character encoding and Flatpak Document Portal polling interval")
        },
        {
            index: 3,
            title: qsTr("Archives & Cache"),
            subtitle: qsTr("Disk-backed archive extraction and stdin staging directory and cache quota")
        },
        {
            index: 4,
            title: qsTr("Keyboard Shortcuts"),
            subtitle: qsTr("Customize global and viewport shortcuts with live conflict detection")
        },
        {
            index: 5,
            title: qsTr("About & Licenses"),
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
        if (idx === 5) {
            DiagnosticsReporter.refresh();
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

    component SettingsCard: Rectangle {
        id: cardRoot

        property string title: ""
        property string subtitle: ""
        default property alias body: cardColumn.data

        Layout.fillWidth: true
        implicitHeight: cardColumn.implicitHeight + DesignTokens.space32
        radius: DesignTokens.radiusMd
        color: DesignTokens.surfaceLow
        border.width: 1
        border.color: DesignTokens.outline

        ColumnLayout {
            id: cardColumn

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: DesignTokens.space16
            spacing: DesignTokens.space12

            ColumnLayout {
                Layout.fillWidth: true
                spacing: DesignTokens.space4
                visible: cardRoot.title.length > 0 || cardRoot.subtitle.length > 0

                Text {
                    Layout.fillWidth: true
                    visible: cardRoot.title.length > 0
                    text: cardRoot.title
                    font.family: DesignTokens.fontDisplay
                    font.pixelSize: DesignTokens.fontSizeTitle
                    font.weight: DesignTokens.fontWeightTitle
                    color: DesignTokens.textPrimary
                    wrapMode: Text.WordWrap
                }

                Text {
                    Layout.fillWidth: true
                    visible: cardRoot.subtitle.length > 0
                    text: cardRoot.subtitle
                    font.family: DesignTokens.fontUi
                    font.pixelSize: DesignTokens.fontSizeLabel
                    color: DesignTokens.textSecondary
                    wrapMode: Text.WordWrap
                }
            }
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
        color: DesignTokens.surface
        border.width: 1
        border.color: badgeRoot.highlighted ? DesignTokens.secondary : DesignTokens.outline

        Text {
            id: badgeText

            anchors.centerIn: parent
            width: Math.min(implicitWidth, badgeRoot.width - DesignTokens.space16)
            text: badgeRoot.text
            font.family: DesignTokens.fontMono
            font.pixelSize: DesignTokens.fontSizeLabel
            color: badgeRoot.highlighted ? DesignTokens.secondary : DesignTokens.textPrimary
            elide: Text.ElideMiddle
            horizontalAlignment: Text.AlignHCenter
        }
    }

    component ActionButton: Button {
        id: btnRoot

        property bool primary: false

        implicitHeight: 30
        implicitWidth: Math.max(64, btnLabel.implicitWidth + DesignTokens.space24)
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
        }
    }

    component SegmentedSelector: Rectangle {
        id: segRoot

        property var options: []
        property var currentValue: null
        property string accessibleGroupName: ""
        signal optionSelected(var value)

        implicitWidth: segRow.implicitWidth + 2
        implicitHeight: 30
        radius: DesignTokens.radiusSm
        color: DesignTokens.surface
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

                    implicitWidth: Math.max(56, segText.implicitWidth + DesignTokens.space24)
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
                        radius: DesignTokens.radiusSm - 1
                        color: {
                            if (segItem.isSelected) {
                                return segRoot.enabled ? DesignTokens.secondary : DesignTokens.surfaceHighest;
                            }
                            if (segRoot.enabled && segMouse.containsMouse) {
                                return DesignTokens.surfaceHigh;
                            }
                            return "transparent";
                        }
                        border.width: segItem.activeFocus ? 2 : 0
                        border.color: DesignTokens.primary
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 1
                        visible: segItem.index > 0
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
                            return segItem.isSelected ? DesignTokens.onSecondary : DesignTokens.textPrimary;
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
                return switchRoot.checked ? DesignTokens.secondary : DesignTokens.surfaceHighest;
            }
            border.width: switchRoot.activeFocus ? 2 : 1
            border.color: {
                if (switchRoot.activeFocus) {
                    return DesignTokens.primary;
                }
                return switchRoot.checked ? DesignTokens.secondary : DesignTokens.outline;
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
                    return switchRoot.checked ? DesignTokens.onSecondary : DesignTokens.textSecondary;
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
                color: sliderRoot.enabled ? DesignTokens.secondary : DesignTokens.outline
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
                return sliderRoot.pressed ? DesignTokens.primary : DesignTokens.secondary;
            }
            border.width: sliderRoot.activeFocus ? 2 : 0
            border.color: DesignTokens.textPrimary
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // 260 px six-category navigation sidebar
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

                Text {
                    Layout.fillWidth: true
                    Layout.bottomMargin: DesignTokens.space8
                    text: qsTr("Preferences")
                    font.family: DesignTokens.fontDisplay
                    font.pixelSize: DesignTokens.fontSizeHeadline
                    font.weight: DesignTokens.fontWeightHeadline
                    color: DesignTokens.textPrimary
                }

                Repeater {
                    model: root.categories

                    delegate: Item {
                        id: categoryItem

                        required property var modelData
                        readonly property int categoryIndex: categoryItem.modelData ? Number(categoryItem.modelData.index) : -1
                        readonly property string categoryTitle: categoryItem.modelData ? String(categoryItem.modelData.title) : ""
                        readonly property bool isSelected: root.activeCategory === categoryItem.categoryIndex

                        Layout.fillWidth: true
                        Layout.preferredHeight: 40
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
                            color: categoryItem.isSelected ? DesignTokens.surfaceHighest : (categoryMouse.containsMouse ? DesignTokens.surfaceHigh : "transparent")
                            border.width: categoryItem.activeFocus ? 2 : 0
                            border.color: DesignTokens.secondary
                        }

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.leftMargin: DesignTokens.space12
                            anchors.rightMargin: DesignTokens.space12
                            text: categoryItem.categoryTitle
                            font.family: DesignTokens.fontUi
                            font.pixelSize: DesignTokens.fontSizeBody
                            font.weight: categoryItem.isSelected ? Font.DemiBold : Font.Medium
                            color: categoryItem.isSelected ? DesignTokens.primary : DesignTokens.textSecondary
                            elide: Text.ElideRight
                            Accessible.ignored: true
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

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: DesignTokens.outline
                }

                ActionButton {
                    Layout.fillWidth: true
                    Layout.topMargin: DesignTokens.space8
                    text: qsTr("Reset All to Defaults")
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

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.maximumWidth: 920
                    spacing: DesignTokens.space4

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Preferences & Encoding Settings")
                        font.family: DesignTokens.fontDisplay
                        font.pixelSize: DesignTokens.fontSizeDisplay
                        font.weight: DesignTokens.fontWeightDisplay
                        color: DesignTokens.textPrimary
                    }

                    Text {
                        Layout.fillWidth: true
                        text: root.categories[root.activeCategory].subtitle
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.textSecondary
                        wrapMode: Text.WordWrap
                    }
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
                            spacing: DesignTokens.space16

                            SettingsCard {
                                title: qsTr("Engine & Performance (SIGBUS-Free pread() I/O)")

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

                                    ActionButton {
                                        text: qsTr("Auto")
                                        primary: PreferencesController.workerThreads === 0
                                        enabled: !PreferencesController.configReadOnly
                                        Accessible.name: qsTr("Use automatic worker thread count")
                                        onClicked: PreferencesController.workerThreads = 0
                                    }

                                    ActionButton {
                                        implicitWidth: 32
                                        text: "-"
                                        enabled: !PreferencesController.configReadOnly && PreferencesController.workerThreads > 0
                                        Accessible.name: qsTr("Decrease worker threads")
                                        onClicked: PreferencesController.workerThreads = Math.max(0, PreferencesController.workerThreads - 1)
                                    }

                                    MonoBadge {
                                        Layout.minimumWidth: 88
                                        text: PreferencesController.workerThreads === 0 ? qsTr("Auto (%1)").arg(PreferencesController.effectiveWorkerThreads) : qsTr("%1").arg(PreferencesController.workerThreads)
                                    }

                                    ActionButton {
                                        implicitWidth: 32
                                        text: "+"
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
                            spacing: DesignTokens.space16

                            SettingsCard {
                                title: qsTr("Appearance")

                                SettingRow {
                                    label: qsTr("Color theme")
                                    hint: qsTr("Switch between dark and light Material 3 palettes immediately")

                                    SegmentedSelector {
                                        options: root.themeOptions
                                        currentValue: PreferencesController.isDarkTheme ? "dark" : "light"
                                        enabled: !PreferencesController.configReadOnly
                                        accessibleGroupName: qsTr("Color theme")
                                        onOptionSelected: function (val) {
                                            PreferencesController.theme = String(val);
                                        }
                                    }
                                }
                            }

                            SettingsCard {
                                title: qsTr("Viewport & Typography")

                                SettingRow {
                                    label: qsTr("Monospace font size")
                                    hint: qsTr("JetBrains Mono with CJK fallback (9–28 px); live-applied to all tabs")

                                    ActionButton {
                                        implicitWidth: 32
                                        text: "-"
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

                                    ActionButton {
                                        implicitWidth: 32
                                        text: "+"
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
                                    color: DesignTokens.surface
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
                                    label: qsTr("Show line numbers")
                                    hint: qsTr("Render line number gutter and bookmark indicators alongside log rows")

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
                            spacing: DesignTokens.space16

                            SettingsCard {
                                title: qsTr("Encoding & Tail")

                                SettingRow {
                                    label: qsTr("Default fallback encoding")
                                    hint: qsTr("Applied when BOM, UTF-8 validation, and uchardet detection are inconclusive")

                                    ComboBox {
                                        id: encodingCombo

                                        implicitWidth: 180
                                        implicitHeight: 32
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
                                            radius: DesignTokens.radiusSm
                                            color: encodingCombo.enabled ? DesignTokens.surface : DesignTokens.surfaceBase
                                            border.width: encodingCombo.activeFocus ? 2 : 1
                                            border.color: encodingCombo.activeFocus ? DesignTokens.secondary : DesignTokens.outline
                                        }

                                        contentItem: Text {
                                            leftPadding: DesignTokens.space12
                                            rightPadding: DesignTokens.space24
                                            text: encodingCombo.displayText
                                            font.family: DesignTokens.fontMono
                                            font.pixelSize: DesignTokens.fontSizeLabel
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
                                                color: encDelegate.highlighted ? DesignTokens.surfaceHigh : (encodingCombo.currentIndex === encDelegate.index ? DesignTokens.surfaceHighest : DesignTokens.surfaceBase)
                                            }

                                            contentItem: Text {
                                                text: encDelegate.modelData
                                                font.family: DesignTokens.fontMono
                                                font.pixelSize: DesignTokens.fontSizeLabel
                                                font.weight: encodingCombo.currentIndex === encDelegate.index ? Font.DemiBold : Font.Normal
                                                color: encodingCombo.currentIndex === encDelegate.index ? DesignTokens.secondary : DesignTokens.textPrimary
                                                verticalAlignment: Text.AlignVCenter
                                                elide: Text.ElideRight
                                            }
                                        }

                                        popup: Popup {
                                            id: encodingPopup

                                            y: encodingCombo.height + 2
                                            width: encodingCombo.width
                                            implicitHeight: encodingListView.implicitHeight + 4
                                            padding: 2

                                            background: Rectangle {
                                                radius: DesignTokens.radiusSm
                                                color: DesignTokens.surfaceBase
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
                            spacing: DesignTokens.space16

                            SettingsCard {
                                title: qsTr("Archives & Cache")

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

                            SettingsCard {
                                title: qsTr("Keyboard Shortcuts")
                                subtitle: qsTr("Click Record on any action and press a new key combination. Duplicate assignments are blocked inline.")

                                RowLayout {
                                    Layout.fillWidth: true

                                    Text {
                                        Layout.fillWidth: true
                                        text: qsTr("%1 actions configured").arg(PreferencesController.shortcutEntries.length)
                                        font.family: DesignTokens.fontUi
                                        font.pixelSize: DesignTokens.fontSizeLabel
                                        color: DesignTokens.textSecondary
                                    }

                                    ActionButton {
                                        text: qsTr("Restore defaults")
                                        enabled: !PreferencesController.configReadOnly
                                        Accessible.name: qsTr("Restore default keyboard shortcuts")
                                        onClicked: {
                                            root.recordingActionId = "";
                                            root.shortcutErrorMessage = "";
                                            PreferencesController.restoreDefaultShortcuts();
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: DesignTokens.outline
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
                                        color: shortcutRow.isRecording ? DesignTokens.surfaceHigh : (shortcutRow.index % 2 === 0 ? DesignTokens.surface : DesignTokens.surfaceLow)
                                        border.width: shortcutRow.isRecording ? 1 : 0
                                        border.color: DesignTokens.secondary

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: DesignTokens.space12
                                            anchors.rightMargin: DesignTokens.space12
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

                                            MonoBadge {
                                                Layout.minimumWidth: 120
                                                highlighted: shortcutRow.isRecording
                                                text: {
                                                    if (shortcutRow.isRecording) {
                                                        return qsTr("Press keys...");
                                                    }
                                                    return shortcutRow.currentSeq.length > 0 ? shortcutRow.currentSeq : qsTr("Unassigned");
                                                }
                                            }

                                            ActionButton {
                                                text: shortcutRow.isRecording ? qsTr("Cancel") : qsTr("Record")
                                                primary: shortcutRow.isRecording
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

                                            ActionButton {
                                                text: qsTr("Remove")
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
                            spacing: DesignTokens.space16

                            SettingsCard {
                                title: qsTr("About & Licenses")

                                SettingRow {
                                    label: qsTr("QLogg %1 — %2").arg(PreferencesController.appVersion).arg(PreferencesController.appId)
                                    hint: qsTr("Licensed under %1. Third-party notices bundled in THIRD_PARTY_NOTICES.md: Qt 6 (LGPL-3.0-only), Vectorscan, libpcre2-8, CRoaring, libarchive, uchardet, zlib, zstd, liblzma, libbz2, and OFL-1.1 fonts (Space Grotesk, Inter, JetBrains Mono).").arg(PreferencesController.licenseId)

                                    MonoBadge {
                                        text: PreferencesController.licenseId
                                    }
                                }

                                SettingRow {
                                    label: qsTr("Configuration store")
                                    hint: PreferencesController.configFilePath.length > 0 ? qsTr("%1 — atomic saves via QSaveFile with pre-migration backups").arg(PreferencesController.configFilePath) : qsTr("Atomic saves via QSaveFile with pre-migration backups")

                                    MonoBadge {
                                        text: qsTr("config.json (schemaVersion: %1)").arg(PreferencesController.configSchemaVersion)
                                    }
                                }
                            }

                            SettingsCard {
                                title: qsTr("Third-Party Notices (THIRD_PARTY_NOTICES.md)")
                                subtitle: qsTr("Scroll to inspect license texts, upstream versions, and source attributions.")

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 220
                                    radius: DesignTokens.radiusSm
                                    color: DesignTokens.surface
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
                                            font.pixelSize: DesignTokens.fontSizeLabel
                                            color: DesignTokens.textPrimary
                                            selectionColor: DesignTokens.secondary
                                            selectedTextColor: DesignTokens.onSecondary
                                            Accessible.name: qsTr("Third-party license notices")
                                        }
                                    }
                                }
                            }

                            SettingsCard {
                                title: qsTr("Diagnostics")

                                SettingRow {
                                    label: qsTr("System & Engine Report")
                                    hint: DiagnosticsReporter.summaryText

                                    ActionButton {
                                        text: qsTr("Refresh")
                                        Accessible.name: qsTr("Refresh diagnostics report")
                                        onClicked: DiagnosticsReporter.refresh()
                                    }

                                    ActionButton {
                                        text: qsTr("Copy diagnostics report")
                                        primary: true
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
                                    color: DesignTokens.liveBadgeBg
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 220
                                    radius: DesignTokens.radiusSm
                                    color: DesignTokens.surface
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
                                            font.pixelSize: DesignTokens.fontSizeLabel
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
            }
        }
    }
}
