// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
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

    readonly property int jsonHighlightCapBytes: 262144
    readonly property string rawOutput: ScratchpadPipelineController.outputPreview

    readonly property bool isValidJsonOutput: {
        if (ScratchpadPipelineController.isHexPreview || ScratchpadPipelineController.isPreviewTruncated) {
            return false;
        }
        const t = root.rawOutput.trim();
        if (t.length === 0 || t.length > root.jsonHighlightCapBytes) {
            return false;
        }
        const first = t.charAt(0);
        if (first !== "{" && first !== "[") {
            return false;
        }
        try {
            JSON.parse(t);
            return true;
        } catch (e) {
            return false;
        }
    }

    readonly property int outputLineCount: root.rawOutput.length === 0 ? 0 : root.rawOutput.split("\n").length
    readonly property bool useJsonHighlight: root.isValidJsonOutput
    readonly property string highlightedOutputHtml: root.useJsonHighlight ? root.highlightJsonHtml(root.rawOutput) : ""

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

    function escapeHtml(value) {
        return value.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");
    }

    function highlightJsonHtml(text) {
        const keyColor = DesignTokens.secondary.toString();
        const strColor = DesignTokens.isDark ? "#86EFAC" : "#15803D";
        const numColor = DesignTokens.severityWarn.toString();
        const boolColor = DesignTokens.primary.toString();
        const tokenRe = /("(?:\\.|[^"\\])*")(\s*:)?|\b(true|false|null)\b|-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?/g;
        let html = "<pre style=\"margin:0;white-space:pre-wrap;font-family:'JetBrains Mono',monospace;\">";
        let lastIndex = 0;
        let match;
        while ((match = tokenRe.exec(text)) !== null) {
            if (match.index > lastIndex) {
                html += root.escapeHtml(text.substring(lastIndex, match.index));
            }
            const full = match[0];
            if (match[1] !== undefined) {
                if (match[2] !== undefined) {
                    html += "<span style=\"color:" + keyColor + ";\">" + root.escapeHtml(match[1]) + "</span>" + root.escapeHtml(match[2]);
                } else {
                    html += "<span style=\"color:" + strColor + ";\">" + root.escapeHtml(full) + "</span>";
                }
            } else if (match[3] !== undefined) {
                html += "<span style=\"color:" + boolColor + ";font-weight:600;\">" + root.escapeHtml(full) + "</span>";
            } else {
                html += "<span style=\"color:" + numColor + ";\">" + root.escapeHtml(full) + "</span>";
            }
            lastIndex = tokenRe.lastIndex;
        }
        if (lastIndex < text.length) {
            html += root.escapeHtml(text.substring(lastIndex));
        }
        html += "</pre>";
        return html;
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

    function utf8ByteLength(text) {
        let bytes = 0;
        for (let i = 0; i < text.length; ++i) {
            const code = text.charCodeAt(i);
            if (code < 0x80) {
                bytes += 1;
            } else if (code < 0x800) {
                bytes += 2;
            } else if (code >= 0xD800 && code <= 0xDBFF) {
                bytes += 4;
                ++i;
            } else {
                bytes += 3;
            }
        }
        return bytes;
    }

    component PaneHeader: Rectangle {
        id: paneHeaderRoot

        property string title: ""
        default property alias trailing: trailingRow.data

        Layout.fillWidth: true
        Layout.preferredHeight: 38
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

            Text {
                Layout.fillWidth: true
                text: paneHeaderRoot.title
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeLabel
                font.weight: Font.Medium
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
        font.pixelSize: DesignTokens.fontSizeMonoSm
        color: DesignTokens.textPrimary
        placeholderTextColor: DesignTokens.textSecondary
        selectionColor: DesignTokens.secondary
        selectedTextColor: DesignTokens.onSecondary
        padding: DesignTokens.space16

        background: Rectangle {
            color: DesignTokens.surfaceLowest
            border.width: codeRoot.activeFocus ? 1 : 0
            border.color: DesignTokens.primary
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Full-width Stitch page header
        QLoggPageHeader {
            Layout.fillWidth: true
            title: qsTr("Scratchpad & Payload Decoder")
            subtitle: qsTr("Chain binary-safe decoders (JSON, XML, Base64, JWT, URL, Hex, HTML, Unix time, gzip) on raw log snippets.")

            QLoggChip {
                visible: ScratchpadPipelineController.detectedFormatLabel.length > 0
                interactive: true
                pill: true
                tone: "info"
                active: true
                enabled: root.canAddStage
                text: qsTr("Auto-detected: %1 +").arg(ScratchpadPipelineController.detectedFormatLabel)
                Accessible.name: qsTr("Detected format %1. Add it to the pipeline.").arg(ScratchpadPipelineController.detectedFormatLabel)
                onClicked: ScratchpadPipelineController.applyDetectedFormat()
            }

            BusyIndicator {
                Layout.preferredWidth: 22
                Layout.preferredHeight: 22
                running: root.running
                visible: root.running
                Accessible.name: qsTr("Pipeline running")
            }

            QLoggButton {
                text: qsTr("Paste clipboard")
                variant: "outlined"
                iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/paste.svg"
                Accessible.name: qsTr("Paste clipboard into raw input")
                onClicked: ScratchpadPipelineController.pasteClipboard()
            }

            QLoggButton {
                text: qsTr("Clear")
                variant: "ghost"
                compact: true
                enabled: ScratchpadPipelineController.rawInput.length > 0 || root.hasOutput
                Accessible.name: qsTr("Clear raw input and output")
                onClicked: ScratchpadPipelineController.clear()
            }

            QLoggButton {
                text: qsTr("Copy formatted")
                variant: "outlined"
                iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/copy.svg"
                enabled: root.hasOutput
                Accessible.name: qsTr("Copy formatted output preview")
                onClicked: ScratchpadPipelineController.copyFormatted()
            }

            QLoggButton {
                visible: root.running
                text: qsTr("Cancel")
                variant: "danger"
                Accessible.name: qsTr("Cancel the running pipeline")
                onClicked: ScratchpadPipelineController.cancel()
            }

            QLoggButton {
                text: qsTr("Run pipeline")
                variant: "primary"
                enabled: !root.running && ScratchpadPipelineController.rawInput.length > 0
                Accessible.name: qsTr("Run the decoder pipeline")
                onClicked: ScratchpadPipelineController.run()
            }
        }

        // Active chained decoder pipeline bar
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: pipelineRow.implicitHeight + DesignTokens.space20
            color: DesignTokens.surfaceLow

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
                anchors.leftMargin: DesignTokens.space24
                anchors.rightMargin: DesignTokens.space24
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
                        text: qsTr("No decoders yet. Add one below or click the auto-detected badge.")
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
                                        return DesignTokens.errorContainerFg;
                                    }
                                    if (stageItem.skipped) {
                                        return DesignTokens.textSecondary;
                                    }
                                    return DesignTokens.onPrimary;
                                }

                                width: chipRow.implicitWidth + DesignTokens.space16
                                height: 28
                                radius: DesignTokens.radiusPill
                                color: {
                                    if (stageItem.failed) {
                                        return DesignTokens.errorContainer;
                                    }
                                    if (stageItem.skipped) {
                                        return DesignTokens.surfaceHigh;
                                    }
                                    return DesignTokens.primary;
                                }
                                border.width: stageItem.failed ? 1 : 0
                                border.color: DesignTokens.severityError

                                Accessible.role: Accessible.ListItem
                                Accessible.name: stageItem.failed ? qsTr("Stage %1: %2, failed").arg(stageItem.index + 1).arg(stageItem.stageLabel) : qsTr("Stage %1: %2").arg(stageItem.index + 1).arg(stageItem.stageLabel)

                                Row {
                                    id: chipRow

                                    anchors.centerIn: parent
                                    spacing: 2

                                    QLoggIconButton {
                                        anchors.verticalCenter: parent.verticalCenter
                                        implicitWidth: 22
                                        implicitHeight: 22
                                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/arrow-up.svg"
                                        iconSize: 13
                                        iconRotation: -90
                                        iconColor: chipRect.chipFg
                                        circular: true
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

                                    QLoggIconButton {
                                        anchors.verticalCenter: parent.verticalCenter
                                        implicitWidth: 22
                                        implicitHeight: 22
                                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/arrow-up.svg"
                                        iconSize: 13
                                        iconRotation: 90
                                        iconColor: chipRect.chipFg
                                        circular: true
                                        enabled: stageItem.index < root.stages.length - 1 && !root.running
                                        Accessible.name: qsTr("Move stage %1 later").arg(stageItem.index + 1)
                                        onClicked: ScratchpadPipelineController.moveStage(stageItem.index, stageItem.index + 1)
                                    }

                                    QLoggIconButton {
                                        anchors.verticalCenter: parent.verticalCenter
                                        implicitWidth: 22
                                        implicitHeight: 22
                                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/close.svg"
                                        iconSize: 13
                                        iconColor: chipRect.chipFg
                                        circular: true
                                        enabled: !root.running
                                        Accessible.name: qsTr("Remove stage %1").arg(stageItem.index + 1)
                                        onClicked: ScratchpadPipelineController.removeStage(stageItem.index)
                                    }
                                }
                            }
                        }
                    }
                }

                QLoggButton {
                    Layout.alignment: Qt.AlignTop
                    text: qsTr("Clear chain")
                    variant: "ghost"
                    compact: true
                    enabled: root.stages.length > 0 && !root.running
                    Accessible.name: qsTr("Remove all pipeline stages")
                    onClicked: ScratchpadPipelineController.clearStages()
                }
            }
        }

        // Available nine decoders strip
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: decoderFlow.implicitHeight + DesignTokens.space16
            color: DesignTokens.surfaceBase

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
                anchors.leftMargin: DesignTokens.space24
                anchors.rightMargin: DesignTokens.space24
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

                    delegate: QLoggButton {
                        id: decoderButton

                        required property var modelData
                        readonly property string decoderId: decoderButton.modelData ? String(decoderButton.modelData.id) : ""

                        text: decoderButton.modelData ? String(decoderButton.modelData.label) : ""
                        variant: "outlined"
                        compact: true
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
                        text: qsTr("%1 bytes").arg(root.utf8ByteLength(ScratchpadPipelineController.rawInput))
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

                    QLoggChip {
                        visible: root.isValidJsonOutput
                        pill: true
                        tone: "success"
                        monospace: true
                        text: qsTr("Valid JSON · %1 lines").arg(root.outputLineCount)
                    }

                    QLoggChip {
                        visible: ScratchpadPipelineController.isHexPreview
                        pill: true
                        tone: "info"
                        text: qsTr("Hex + ASCII")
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
                        textFormat: root.useJsonHighlight ? TextEdit.RichText : TextEdit.PlainText
                        text: root.useJsonHighlight ? root.highlightedOutputHtml : root.rawOutput
                        placeholderText: qsTr("Decoded output appears here.")
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Formatted output preview")
                        Accessible.readOnly: true
                    }
                }

                // 1 MiB truncated preview bar with full-output actions
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 42
                    visible: ScratchpadPipelineController.isPreviewTruncated
                    color: DesignTokens.bannerWarnBg

                    Accessible.role: Accessible.AlertMessage
                    Accessible.name: truncatedText.text

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: DesignTokens.space16
                        anchors.rightMargin: DesignTokens.space12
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

                        QLoggButton {
                            text: qsTr("Copy full")
                            variant: "outlined"
                            compact: true
                            Accessible.name: qsTr("Copy the full decoded output to the clipboard")
                            onClicked: ScratchpadPipelineController.copyFull()
                        }

                        QLoggButton {
                            text: qsTr("Save to file")
                            variant: "outlined"
                            compact: true
                            Accessible.name: qsTr("Save the full decoded output to a file")
                            onClicked: saveDialog.open()
                        }

                        QLoggButton {
                            text: qsTr("Open as tab")
                            variant: "secondary"
                            compact: true
                            Accessible.name: qsTr("Open the full decoded output as a read-only log tab")
                            onClicked: ScratchpadPipelineController.openAsTab()
                        }
                    }
                }

                // Full-output actions when the preview is not truncated
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 42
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
                        anchors.leftMargin: DesignTokens.space16
                        anchors.rightMargin: DesignTokens.space12
                        spacing: DesignTokens.space8

                        Item {
                            Layout.fillWidth: true
                        }

                        QLoggButton {
                            text: qsTr("Copy full")
                            variant: "outlined"
                            compact: true
                            Accessible.name: qsTr("Copy the full decoded output to the clipboard")
                            onClicked: ScratchpadPipelineController.copyFull()
                        }

                        QLoggButton {
                            text: qsTr("Save to file")
                            variant: "outlined"
                            compact: true
                            Accessible.name: qsTr("Save the full decoded output to a file")
                            onClicked: saveDialog.open()
                        }

                        QLoggButton {
                            text: qsTr("Open as tab")
                            variant: "secondary"
                            compact: true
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
                anchors.leftMargin: DesignTokens.space16
                anchors.rightMargin: DesignTokens.space16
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
