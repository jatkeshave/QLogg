// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root

    property double maxLineNumber: 1
    signal jumpRequested(double oneBasedLine)

    title: qsTr("Jump to Line")
    modal: true
    anchors.centerIn: Overlay.overlay
    standardButtons: Dialog.Ok | Dialog.Cancel
    width: 340

    onOpened: {
        lineInput.text = "";
        lineInput.forceActiveFocus();
    }

    onAccepted: {
        const parsed = Number(lineInput.text.trim());
        if (Number.isFinite(parsed) && parsed >= 1) {
            const clamped = Math.min(Math.floor(parsed), Math.max(1, root.maxLineNumber));
            root.jumpRequested(clamped);
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: DesignTokens.space8

        Label {
            text: qsTr("Line number (1 – %1):").arg(Math.max(1, root.maxLineNumber).toLocaleString())
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            color: DesignTokens.textSecondary
        }

        TextField {
            id: lineInput

            Layout.fillWidth: true
            placeholderText: qsTr("Enter line number")
            inputMethodHints: Qt.ImhDigitsOnly
            Accessible.name: qsTr("Target line number")
            onAccepted: root.accept()
        }
    }
}
