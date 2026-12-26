// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root

    property string title: ""
    property string subtitle: ""
    property int cardPadding: DesignTokens.space20
    property bool showHeaderDivider: true
    property bool highlighted: false
    property alias headerTrailing: headerTrailingRow.data
    default property alias content: bodyColumn.data

    readonly property bool hasHeader: root.title.length > 0 || root.subtitle.length > 0 || headerTrailingRow.children.length > 0

    implicitHeight: rootColumn.implicitHeight + (root.cardPadding > 0 ? 0 : 2)
    radius: DesignTokens.radiusLg
    color: DesignTokens.surfaceLowest
    border.width: 1
    border.color: root.highlighted ? DesignTokens.primary : DesignTokens.outline

    ColumnLayout {
        id: rootColumn

        anchors.fill: parent
        spacing: 0

        Item {
            Layout.fillWidth: true
            implicitHeight: headerRow.implicitHeight + (root.cardPadding > 0 ? root.cardPadding : DesignTokens.space16) + DesignTokens.space12
            visible: root.hasHeader

            RowLayout {
                id: headerRow

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: root.cardPadding > 0 ? root.cardPadding : DesignTokens.space20
                anchors.rightMargin: root.cardPadding > 0 ? root.cardPadding : DesignTokens.space20
                anchors.topMargin: root.cardPadding > 0 ? root.cardPadding : DesignTokens.space16
                spacing: DesignTokens.space12

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: DesignTokens.space4

                    Text {
                        Layout.fillWidth: true
                        visible: root.title.length > 0
                        text: root.title
                        font.family: DesignTokens.fontDisplay
                        font.pixelSize: DesignTokens.fontSizeTitleLg
                        font.weight: DesignTokens.fontWeightTitle
                        color: DesignTokens.textPrimary
                        wrapMode: Text.WordWrap
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: root.subtitle.length > 0
                        text: root.subtitle
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.textSecondary
                        wrapMode: Text.WordWrap
                    }
                }

                RowLayout {
                    id: headerTrailingRow

                    Layout.alignment: Qt.AlignVCenter
                    spacing: DesignTokens.space8
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: root.cardPadding > 0 ? root.cardPadding : 0
                anchors.rightMargin: root.cardPadding > 0 ? root.cardPadding : 0
                height: 1
                visible: root.showHeaderDivider
                color: DesignTokens.outline
            }
        }

        ColumnLayout {
            id: bodyColumn

            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: root.cardPadding
            Layout.rightMargin: root.cardPadding
            Layout.topMargin: root.hasHeader ? (root.cardPadding > 0 ? DesignTokens.space16 : 0) : root.cardPadding
            Layout.bottomMargin: root.cardPadding
            spacing: DesignTokens.space12
        }
    }
}
