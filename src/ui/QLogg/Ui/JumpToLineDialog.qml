// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Dialog {
    id: root

    property double maxLineNumber: 1
    signal jumpRequested(double oneBasedLine)

    title: qsTr("Jump to Line")
    modal: true
    anchors.centerIn: Overlay.overlay
    padding: DesignTokens.space20
    width: 360

    background: Rectangle {
        radius: DesignTokens.radiusLg
        color: DesignTokens.surfaceLowest
        border.width: 1
        border.color: DesignTokens.outline
    }

    header: Item {
        implicitHeight: titleLabel.implicitHeight + DesignTokens.space24

        Text {
            id: titleLabel

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: DesignTokens.space20
            anchors.rightMargin: DesignTokens.space20
            anchors.bottomMargin: DesignTokens.space8
            text: root.title
            font.family: DesignTokens.fontDisplay
            font.pixelSize: DesignTokens.fontSizeTitleLg
            font.weight: DesignTokens.fontWeightTitle
            color: DesignTokens.textPrimary
        }
    }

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
        width: parent.width
        spacing: DesignTokens.space12

        Text {
            Layout.fillWidth: true
            text: qsTr("Line number (1 – %1):").arg(Math.max(1, root.maxLineNumber).toLocaleString())
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            color: DesignTokens.textSecondary
        }

        QLoggTextField {
            id: lineInput

            Layout.fillWidth: true
            monospace: true
            placeholderText: qsTr("Enter line number")
            inputMethodHints: Qt.ImhDigitsOnly
            Accessible.name: qsTr("Target line number")
            onAccepted: root.accept()
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: DesignTokens.space4
            spacing: DesignTokens.space8

            Item {
                Layout.fillWidth: true
            }

            QLoggButton {
                text: qsTr("Cancel")
                variant: "outlined"
                onClicked: root.reject()
            }

            QLoggButton {
                text: qsTr("Jump")
                variant: "primary"
                onClicked: root.accept()
            }
        }
    }
}
