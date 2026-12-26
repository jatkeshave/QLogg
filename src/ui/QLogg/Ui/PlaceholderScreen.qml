// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root

    property string screenTitle: ""
    property string screenDescription: ""
    property string targetPhase: ""

    color: DesignTokens.surface

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - DesignTokens.space32 * 2, 480)
        spacing: DesignTokens.space12

        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: phaseText.implicitWidth + DesignTokens.space16
            Layout.preferredHeight: 24
            radius: DesignTokens.radiusPill
            color: DesignTokens.surfaceHigh
            border.width: 1
            border.color: DesignTokens.outline

            Text {
                id: phaseText

                anchors.centerIn: parent
                text: root.targetPhase
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeLabel
                font.weight: Font.Medium
                color: DesignTokens.secondary
            }
        }

        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: root.screenTitle
            font.family: DesignTokens.fontDisplay
            font.pixelSize: DesignTokens.fontSizeDisplay
            font.weight: Font.DemiBold
            color: DesignTokens.textPrimary
        }

        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: root.screenDescription
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeBody
            color: DesignTokens.textSecondary
        }
    }
}
