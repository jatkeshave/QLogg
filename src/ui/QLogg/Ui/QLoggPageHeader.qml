// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root

    property string title: ""
    property string subtitle: ""
    default property alias actions: actionsRow.data

    implicitHeight: headerLayout.implicitHeight + DesignTokens.space32
    color: DesignTokens.surfaceLowest

    RowLayout {
        id: headerLayout

        anchors.fill: parent
        anchors.leftMargin: DesignTokens.space24
        anchors.rightMargin: DesignTokens.space24
        anchors.topMargin: DesignTokens.space16
        anchors.bottomMargin: DesignTokens.space16
        spacing: DesignTokens.space16

        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 160
            spacing: DesignTokens.space4

            Text {
                id: headingText

                Layout.fillWidth: true
                text: root.title
                font.family: DesignTokens.fontDisplay
                font.pixelSize: DesignTokens.fontSizeDisplay
                font.weight: DesignTokens.fontWeightDisplay
                color: DesignTokens.textPrimary
                elide: Text.ElideRight
                Accessible.role: Accessible.StaticText
                Accessible.name: headingText.text
            }

            Text {
                Layout.fillWidth: true
                visible: root.subtitle.length > 0
                text: root.subtitle
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeBody
                color: DesignTokens.textSecondary
                elide: Text.ElideRight
            }
        }

        RowLayout {
            id: actionsRow

            Layout.alignment: Qt.AlignVCenter
            spacing: DesignTokens.space8
        }
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: DesignTokens.outline
    }
}
