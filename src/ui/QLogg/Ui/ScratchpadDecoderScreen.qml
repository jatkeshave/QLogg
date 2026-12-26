// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Effects
import QtQuick.Layouts
import QLogg.App

Rectangle {
    id: root

    readonly property var stages: ScratchpadPipelineController.stages
    readonly property var decoders: ScratchpadPipelineController.availableDecoders
    readonly property bool running: ScratchpadPipelineController.running
    readonly property bool canAddStage: root.stages.length < ScratchpadPipelineController.maxStages
    readonly property int errorStageIndex: ScratchpadPipelineController.errorStageIndex
    readonly property bool hasOutput: ScratchpadPipelineController.outputBytes > 0

    readonly property string errorBannerText: {
        const msg = ScratchpadPipelineController.errorMessage;
        if (msg.length === 0) {
            return "";
        }
        const idx = root.errorStageIndex;
        if (idx < 0) {
            return msg;
        }
        if (idx === 0) {
            return qsTr("%1 (preserving raw input)").arg(msg);
        }
        return qsTr("%1 (preserving stage %2 output)").arg(msg).arg(idx);
    }

    color: DesignTokens.surface

    Connections {
        target: ScratchpadPipelineController

        function onRawInputChanged() {
            if (rawArea.text !== ScratchpadPipelineController.rawInput) {
                rawArea.text = ScratchpadPipelineController.rawInput;
            }
        }
    }

    function decoderLabel(decoderId) {
        for (let i = 0; i < root.decoders.length; ++i) {
            const entry = root.decoders[i];
            if (entry && String(entry.id) === decoderId) {
                return String(entry.label);
            }
        }
        return decoderId;
    }

    function formatBytes(bytes) {
        const value = Number(bytes);
        if (value < 1024) {
            return qsTr("%1 B").arg(value);
        }
        if (value < 1024 * 1024) {
            return qsTr("%1 KiB").arg((value / 1024).toFixed(1));
        }
        return qsTr("%1 MiB").arg((value / (1024 * 1024)).toFixed(2));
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

    component IconButton: ToolButton {
        id: iconBtn

        property url iconSource: ""
        property color iconColor: DesignTokens.textSecondary
        property real iconRotation: 0

        implicitWidth: 22
        implicitHeight: 22
        hoverEnabled: true

        background: Rectangle {
            radius: DesignTokens.radiusPill
            color: iconBtn.down ? DesignTokens.surfaceHighest : (iconBtn.hovered && iconBtn.enabled ? DesignTokens.surfaceHigh : "transparent")
            border.width: iconBtn.activeFocus ? 2 : 0
            border.color: DesignTokens.primary
        }

        contentItem: Item {
            implicitWidth: 14
            implicitHeight: 14

            Image {
                id: iconImage

                anchors.centerIn: parent
                width: 14
                height: 14
                source: iconBtn.iconSource
                sourceSize: Qt.size(14, 14)
                visible: false
                Accessible.ignored: true
            }

            MultiEffect {
                anchors.fill: iconImage
                rotation: iconBtn.iconRotation
                source: iconImage
                colorization: 1.0
                colorizationColor: iconBtn.enabled ? iconBtn.iconColor : DesignTokens.outline
                Accessible.ignored: true
            }
        }
    }

    component PaneHeader: Rectangle {
        id: paneHeaderRoot

        property string title: ""
        default property alias trailing: trailingRow.data

        Layout.fillWidth: true
        Layout.preferredHeight: 34
        color: DesignTokens.surfaceBase

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: DesignTokens.outline
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: DesignTokens.space12
            anchors.rightMargin: DesignTokens.space12
            spacing: DesignTokens.space8

            Text {
                Layout.fillWidth: true
                text: paneHeaderRoot.title
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeLabel
                font.weight: Font.DemiBold
                color: DesignTokens.textPrimary
                elide: Text.ElideRight
            }

            RowLayout {
                id: trailingRow

                spacing: DesignTokens.space8
            }
        }
    }

    component CodeArea: TextArea {
        id: codeRoot

        selectByMouse: true
        persistentSelection: true
        wrapMode: TextEdit.WrapAnywhere
        textFormat: TextEdit.PlainText
        font.family: DesignTokens.fontMono
        font.pixelSize: DesignTokens.fontSizeMono
        color: DesignTokens.textPrimary
        placeholderTextColor: DesignTokens.textSecondary
        selectionColor: DesignTokens.secondary
        selectedTextColor: DesignTokens.onSecondary
        padding: DesignTokens.space12

        background: Rectangle {
            color: DesignTokens.surface
            border.width: codeRoot.activeFocus ? 1 : 0
            border.color: DesignTokens.secondary
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header: title, auto-detect badge, Paste / Clear / Copy, Cancel / Run
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 56
            color: DesignTokens.surfaceLow

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: DesignTokens.outline
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: DesignTokens.space16
                anchors.rightMargin: DesignTokens.space16
                spacing: DesignTokens.space8

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 160
                    spacing: 0

                    Text {
                        id: screenTitle

                        Layout.fillWidth: true
                        text: qsTr("Scratchpad & Payload Decoder")
                        font.family: DesignTokens.fontDisplay
                        font.pixelSize: DesignTokens.fontSizeHeadline
                        font.weight: DesignTokens.fontWeightHeadline
                        color: DesignTokens.textPrimary
                        elide: Text.ElideRight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: screenTitle.text
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Off-thread binary-safe pipeline · ≤ %1 stages · 16 MiB/stage cap · 32 MiB working memory").arg(ScratchpadPipelineController.maxStages)
                        font.family: DesignTokens.fontUi
                        font.pixelSize: 11
                        color: DesignTokens.textSecondary
                        elide: Text.ElideRight
                    }
                }

                // Auto-detect badge (click to append the detected decoder)
                Item {
                    id: detectBadge

                    visible: ScratchpadPipelineController.detectedFormatLabel.length > 0
                    implicitWidth: detectText.implicitWidth + DesignTokens.space20
                    implicitHeight: 26
                    activeFocusOnTab: true
                    enabled: root.canAddStage

                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Detected format %1. Add it to the pipeline.").arg(ScratchpadPipelineController.detectedFormatLabel)

                    Keys.onReturnPressed: ScratchpadPipelineController.applyDetectedFormat()
                    Keys.onEnterPressed: ScratchpadPipelineController.applyDetectedFormat()
                    Keys.onSpacePressed: ScratchpadPipelineController.applyDetectedFormat()

                    Rectangle {
                        anchors.fill: parent
                        radius: DesignTokens.radiusPill
                        color: detectMouse.containsMouse ? DesignTokens.surfaceHighest : DesignTokens.surfaceHigh
                        border.width: detectBadge.activeFocus ? 2 : 1
                        border.color: DesignTokens.secondary
                    }

                    Text {
                        id: detectText

                        anchors.centerIn: parent
                        text: qsTr("Auto-detected: %1 +").arg(ScratchpadPipelineController.detectedFormatLabel)
                        font.family: DesignTokens.fontUi
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        color: DesignTokens.secondary
                        Accessible.ignored: true
                    }

                    MouseArea {
                        id: detectMouse

                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: ScratchpadPipelineController.applyDetectedFormat()
                    }
                }

                BusyIndicator {
                    Layout.preferredWidth: 24
                    Layout.preferredHeight: 24
                    running: root.running
                    visible: root.running
                    Accessible.name: qsTr("Pipeline running")
                }

                ActionButton {
                    text: qsTr("Paste")
                    Accessible.name: qsTr("Paste clipboard into raw input")
                    onClicked: ScratchpadPipelineController.pasteClipboard()
                }

                ActionButton {
                    text: qsTr("Clear")
                    enabled: ScratchpadPipelineController.rawInput.length > 0 || root.hasOutput
                    Accessible.name: qsTr("Clear raw input and output")
                    onClicked: ScratchpadPipelineController.clear()
                }

                ActionButton {
                    text: qsTr("Copy")
                    enabled: root.hasOutput
                    Accessible.name: qsTr("Copy formatted output preview")
                    onClicked: ScratchpadPipelineController.copyFormatted()
                }

                ActionButton {
                    visible: root.running
                    text: qsTr("Cancel")
                    Accessible.name: qsTr("Cancel the running pipeline")
                    onClicked: ScratchpadPipelineController.cancel()
                }

                ActionButton {
                    text: qsTr("Run Pipeline")
                    primary: true
                    enabled: !root.running && ScratchpadPipelineController.rawInput.length > 0
                    Accessible.name: qsTr("Run the decoder pipeline")
                    onClicked: ScratchpadPipelineController.run()
                }
            }
        }

        // Active chained decoder pipeline bar
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: pipelineRow.implicitHeight + DesignTokens.space20
            color: DesignTokens.surfaceBase

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: DesignTokens.outline
            }

            RowLayout {
                id: pipelineRow

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: DesignTokens.space20
                anchors.rightMargin: DesignTokens.space20
                spacing: DesignTokens.space8

                Text {
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: 5
                    text: qsTr("Pipeline (%1 / %2):").arg(root.stages.length).arg(ScratchpadPipelineController.maxStages)
                    font.family: DesignTokens.fontUi
                    font.pixelSize: DesignTokens.fontSizeLabel
                    font.weight: Font.DemiBold
                    color: DesignTokens.textSecondary
                }

                Flow {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 120
                    Layout.preferredWidth: 120
                    spacing: DesignTokens.space8

                    Text {
                        visible: root.stages.length === 0
                        height: 28
                        text: qsTr("No decoders yet. Add one below or click the auto-detect badge.")
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.textSecondary
                        verticalAlignment: Text.AlignVCenter
                    }

                    Repeater {
                        model: root.stages

                        delegate: Row {
                            id: stageItem

                            required property string modelData
                            required property int index
                            readonly property string stageLabel: root.decoderLabel(stageItem.modelData)
                            readonly property bool failed: stageItem.index === root.errorStageIndex
                            readonly property bool skipped: root.errorStageIndex >= 0 && stageItem.index > root.errorStageIndex

                            spacing: DesignTokens.space8

                            Text {
                                visible: stageItem.index > 0
                                height: 28
                                text: "→"
                                font.family: DesignTokens.fontUi
                                font.pixelSize: DesignTokens.fontSizeBody
                                font.weight: Font.DemiBold
                                color: DesignTokens.textSecondary
                                verticalAlignment: Text.AlignVCenter
                                Accessible.ignored: true
                            }

                            Rectangle {
                                id: chipRect

                                readonly property color chipFg: {
                                    if (stageItem.failed) {
                                        return DesignTokens.bannerErrorFg;
                                    }
                                    if (stageItem.skipped) {
                                        return DesignTokens.textSecondary;
                                    }
                                    return DesignTokens.onSecondary;
                                }

                                width: chipRow.implicitWidth + DesignTokens.space16
                                height: 28
                                radius: DesignTokens.radiusPill
                                color: {
                                    if (stageItem.failed) {
                                        return DesignTokens.bannerErrorBg;
                                    }
                                    if (stageItem.skipped) {
                                        return DesignTokens.surfaceHigh;
                                    }
                                    return DesignTokens.secondary;
                                }
                                border.width: stageItem.failed ? 1 : 0
                                border.color: DesignTokens.severityError

                                Accessible.role: Accessible.ListItem
                                Accessible.name: stageItem.failed ? qsTr("Stage %1: %2, failed").arg(stageItem.index + 1).arg(stageItem.stageLabel) : qsTr("Stage %1: %2").arg(stageItem.index + 1).arg(stageItem.stageLabel)

                                Row {
                                    id: chipRow

                                    anchors.centerIn: parent
                                    spacing: 2

                                    IconButton {
                                        anchors.verticalCenter: parent.verticalCenter
                                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/arrow-up.svg"
                                        iconRotation: -90
                                        iconColor: chipRect.chipFg
                                        enabled: stageItem.index > 0 && !root.running
                                        Accessible.name: qsTr("Move stage %1 earlier").arg(stageItem.index + 1)
                                        onClicked: ScratchpadPipelineController.moveStage(stageItem.index, stageItem.index - 1)
                                    }

                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        leftPadding: 2
                                        rightPadding: 2
                                        text: qsTr("%1. %2").arg(stageItem.index + 1).arg(stageItem.stageLabel)
                                        font.family: DesignTokens.fontUi
                                        font.pixelSize: DesignTokens.fontSizeLabel
                                        font.weight: Font.Medium
                                        color: chipRect.chipFg
                                        Accessible.ignored: true
                                    }

                                    IconButton {
                                        anchors.verticalCenter: parent.verticalCenter
                                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/arrow-up.svg"
                                        iconRotation: 90
                                        iconColor: chipRect.chipFg
                                        enabled: stageItem.index < root.stages.length - 1 && !root.running
                                        Accessible.name: qsTr("Move stage %1 later").arg(stageItem.index + 1)
                                        onClicked: ScratchpadPipelineController.moveStage(stageItem.index, stageItem.index + 1)
                                    }

                                    IconButton {
                                        anchors.verticalCenter: parent.verticalCenter
                                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/close.svg"
                                        iconColor: chipRect.chipFg
                                        enabled: !root.running
                                        Accessible.name: qsTr("Remove stage %1").arg(stageItem.index + 1)
                                        onClicked: ScratchpadPipelineController.removeStage(stageItem.index)
                                    }
                                }
                            }
                        }
                    }
                }

                ActionButton {
                    Layout.alignment: Qt.AlignTop
                    text: qsTr("Clear Chain")
                    enabled: root.stages.length > 0 && !root.running
                    Accessible.name: qsTr("Remove all pipeline stages")
                    onClicked: ScratchpadPipelineController.clearStages()
                }
            }
        }

        // Available nine decoders
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: decoderFlow.implicitHeight + DesignTokens.space16
            color: DesignTokens.surfaceLow

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: DesignTokens.outline
            }

            Flow {
                id: decoderFlow

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: DesignTokens.space20
                anchors.rightMargin: DesignTokens.space20
                spacing: 6

                Text {
                    height: 30
                    rightPadding: DesignTokens.space4
                    text: root.canAddStage ? qsTr("Add decoder:") : qsTr("Stage limit reached (%1):").arg(ScratchpadPipelineController.maxStages)
                    font.family: DesignTokens.fontUi
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    color: root.canAddStage ? DesignTokens.textSecondary : DesignTokens.severityWarn
                    verticalAlignment: Text.AlignVCenter
                }

                Repeater {
                    model: root.decoders

                    delegate: ActionButton {
                        id: decoderButton

                        required property var modelData
                        readonly property string decoderId: decoderButton.modelData ? String(decoderButton.modelData.id) : ""

                        text: decoderButton.modelData ? String(decoderButton.modelData.label) : ""
                        enabled: root.canAddStage && !root.running
                        Accessible.name: qsTr("Add %1 decoder stage").arg(decoderButton.text)
                        onClicked: ScratchpadPipelineController.addStage(decoderButton.decoderId)
                    }
                }
            }
        }

        // Inline stage error banner (output of step k - 1 stays visible)
        StatusBanner {
            Layout.fillWidth: true
            severity: "error"
            message: root.errorBannerText
            dismissible: false
        }

        // 50/50 Raw input / Formatted output split
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                Layout.horizontalStretchFactor: 1
                spacing: 0

                PaneHeader {
                    title: qsTr("Raw input")

                    Text {
                        text: qsTr("%1 chars").arg(ScratchpadPipelineController.rawInput.length)
                        font.family: DesignTokens.fontMono
                        font.pixelSize: 11
                        color: DesignTokens.textSecondary
                    }
                }

                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical.policy: ScrollBar.AsNeeded

                    CodeArea {
                        id: rawArea

                        placeholderText: qsTr("Paste an encoded payload, or use “Send to Scratchpad” from the log viewer…")
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Raw input payload")
                        Component.onCompleted: rawArea.text = ScratchpadPipelineController.rawInput
                        onTextChanged: {
                            if (rawArea.text !== ScratchpadPipelineController.rawInput) {
                                ScratchpadPipelineController.rawInput = rawArea.text;
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: DesignTokens.outline
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                Layout.horizontalStretchFactor: 1
                spacing: 0

                PaneHeader {
                    title: qsTr("Formatted output (preview cap: 1 MiB)")

                    Rectangle {
                        visible: ScratchpadPipelineController.isHexPreview
                        implicitWidth: hexText.implicitWidth + DesignTokens.space12
                        implicitHeight: 20
                        radius: DesignTokens.radiusPill
                        color: DesignTokens.bannerInfoBg
                        Accessible.role: Accessible.Indicator
                        Accessible.name: hexText.text

                        Text {
                            id: hexText

                            anchors.centerIn: parent
                            text: qsTr("Hex + ASCII")
                            font.family: DesignTokens.fontUi
                            font.pixelSize: 11
                            font.weight: Font.Medium
                            color: DesignTokens.bannerInfoFg
                            Accessible.ignored: true
                        }
                    }

                    Text {
                        text: root.formatBytes(ScratchpadPipelineController.outputBytes)
                        font.family: DesignTokens.fontMono
                        font.pixelSize: 11
                        color: DesignTokens.textSecondary
                    }
                }

                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical.policy: ScrollBar.AsNeeded

                    CodeArea {
                        id: outputArea

                        readOnly: true
                        text: ScratchpadPipelineController.outputPreview
                        placeholderText: qsTr("Decoded output appears here.")
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Formatted output preview")
                        Accessible.readOnly: true
                    }
                }

                // 1 MiB truncated preview bar with full-output actions
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 40
                    visible: ScratchpadPipelineController.isPreviewTruncated
                    color: DesignTokens.bannerWarnBg

                    Accessible.role: Accessible.AlertMessage
                    Accessible.name: truncatedText.text

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space12
                        anchors.rightMargin: DesignTokens.space8
                        spacing: DesignTokens.space8

                        Text {
                            id: truncatedText

                            Layout.fillWidth: true
                            text: qsTr("Preview truncated at 1 MiB of %1.").arg(root.formatBytes(ScratchpadPipelineController.outputBytes))
                            font.family: DesignTokens.fontUi
                            font.pixelSize: DesignTokens.fontSizeLabel
                            color: DesignTokens.bannerWarnFg
                            elide: Text.ElideRight
                            Accessible.ignored: true
                        }

                        ActionButton {
                            text: qsTr("Copy full")
                            Accessible.name: qsTr("Copy the full decoded output to the clipboard")
                            onClicked: ScratchpadPipelineController.copyFull()
                        }

                        ActionButton {
                            text: qsTr("Save to file")
                            Accessible.name: qsTr("Save the full decoded output to a file")
                            onClicked: saveDialog.open()
                        }

                        ActionButton {
                            text: qsTr("Open as tab")
                            Accessible.name: qsTr("Open the full decoded output as a read-only log tab")
                            onClicked: ScratchpadPipelineController.openAsTab()
                        }
                    }
                }

                // Full-output actions when the preview is not truncated
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 40
                    visible: !ScratchpadPipelineController.isPreviewTruncated && root.hasOutput
                    color: DesignTokens.surfaceLow

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        height: 1
                        color: DesignTokens.outline
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space12
                        anchors.rightMargin: DesignTokens.space8
                        spacing: DesignTokens.space8

                        Item {
                            Layout.fillWidth: true
                        }

                        ActionButton {
                            text: qsTr("Copy full")
                            Accessible.name: qsTr("Copy the full decoded output to the clipboard")
                            onClicked: ScratchpadPipelineController.copyFull()
                        }

                        ActionButton {
                            text: qsTr("Save to file")
                            Accessible.name: qsTr("Save the full decoded output to a file")
                            onClicked: saveDialog.open()
                        }

                        ActionButton {
                            text: qsTr("Open as tab")
                            Accessible.name: qsTr("Open the full decoded output as a read-only log tab")
                            onClicked: ScratchpadPipelineController.openAsTab()
                        }
                    }
                }
            }
        }

        // Limits footer
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            color: DesignTokens.surfaceLow

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: DesignTokens.outline
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: DesignTokens.space12
                anchors.rightMargin: DesignTokens.space12
                spacing: DesignTokens.space16

                Text {
                    Layout.fillWidth: true
                    text: qsTr("Limits: JSON/XML depth ≤ 512 · XML attrs ≤ 256 · entityExpansionLimit(2) · DTD rejected")
                    font.family: DesignTokens.fontUi
                    font.pixelSize: 11
                    color: DesignTokens.textSecondary
                    elide: Text.ElideRight
                }

                Text {
                    text: qsTr("Retained buffers: raw + stage k-1")
                    font.family: DesignTokens.fontUi
                    font.pixelSize: 11
                    color: DesignTokens.textSecondary
                }
            }
        }
    }

    FileDialog {
        id: saveDialog

        title: qsTr("Save Decoded Output")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("Text Files (*.txt *.json *.xml *.log)"), qsTr("All Files (*)")]
        onAccepted: ScratchpadPipelineController.saveToFile(saveDialog.selectedFile)
    }
}
