// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: root

    property var bookmarks: []
    signal jumpToBookmark(double zeroBasedLine)
    signal removeBookmark(double zeroBasedLine)
    signal clearAllBookmarks

    width: 320
    height: Math.min(380, Math.max(132, contentColumn.implicitHeight + DesignTokens.space32))
    padding: DesignTokens.space16
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        radius: DesignTokens.radiusLg
        color: DesignTokens.surfaceLowest
        border.width: 1
        border.color: DesignTokens.outline
    }

    ColumnLayout {
        id: contentColumn

        anchors.fill: parent
        spacing: DesignTokens.space12

        RowLayout {
            Layout.fillWidth: true
            spacing: DesignTokens.space8

            Text {
                Layout.fillWidth: true
                text: qsTr("Bookmarks (%1)").arg(root.bookmarks.length)
                font.family: DesignTokens.fontDisplay
                font.pixelSize: DesignTokens.fontSizeTitleLg
                font.weight: DesignTokens.fontWeightTitle
                color: DesignTokens.textPrimary
            }

            QLoggButton {
                text: qsTr("Clear all")
                variant: "ghost"
                compact: true
                enabled: root.bookmarks.length > 0
                onClicked: root.clearAllBookmarks()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: DesignTokens.outline
        }

        Text {
            Layout.fillWidth: true
            visible: root.bookmarks.length === 0
            text: qsTr("No bookmarks in this tab. Press Ctrl+B to bookmark the current line.")
            wrapMode: Text.WordWrap
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            color: DesignTokens.textSecondary
        }

        ListView {
            id: bookmarkList

            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: Math.min(240, root.bookmarks.length * 38)
            visible: root.bookmarks.length > 0
            clip: true
            spacing: 2
            model: root.bookmarks

            delegate: ItemDelegate {
                id: bookmarkRow

                required property double modelData

                width: bookmarkList.width
                height: 36

                background: Rectangle {
                    radius: DesignTokens.radiusSm
                    color: bookmarkRow.hovered ? DesignTokens.surfaceLow : "transparent"
                }

                onClicked: {
                    root.jumpToBookmark(bookmarkRow.modelData);
                    root.close();
                }

                contentItem: RowLayout {
                    spacing: DesignTokens.space8

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Line %1").arg(bookmarkRow.modelData + 1)
                        font.family: DesignTokens.fontMono
                        font.pixelSize: DesignTokens.fontSizeMonoSm
                        color: DesignTokens.textPrimary
                        verticalAlignment: Text.AlignVCenter
                    }

                    QLoggIconButton {
                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/delete.svg"
                        iconSize: 15
                        destructiveHover: true
                        Accessible.name: qsTr("Delete bookmark at line %1").arg(bookmarkRow.modelData + 1)
                        onClicked: root.removeBookmark(bookmarkRow.modelData)
                    }
                }
            }
        }
    }
}
