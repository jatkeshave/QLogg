// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import QtQuick.Layouts

Popup {
    id: root

    property var bookmarks: []
    signal jumpToBookmark(double zeroBasedLine)
    signal removeBookmark(double zeroBasedLine)
    signal clearAllBookmarks

    width: 300
    height: Math.min(360, Math.max(120, contentColumn.implicitHeight + DesignTokens.space24))
    padding: DesignTokens.space12
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        radius: DesignTokens.radiusMd
        color: DesignTokens.surfaceBase
        border.width: 1
        border.color: DesignTokens.outline
    }

    ColumnLayout {
        id: contentColumn

        anchors.fill: parent
        spacing: DesignTokens.space8

        RowLayout {
            Layout.fillWidth: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Bookmarks (%1)").arg(root.bookmarks.length)
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeTitle
                font.weight: Font.DemiBold
                color: DesignTokens.textPrimary
            }

            Button {
                text: qsTr("Clear all")
                enabled: root.bookmarks.length > 0
                flat: true
                onClicked: root.clearAllBookmarks()
            }
        }

        Label {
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
            Layout.preferredHeight: Math.min(240, root.bookmarks.length * 36)
            visible: root.bookmarks.length > 0
            clip: true
            model: root.bookmarks

            delegate: ItemDelegate {
                id: bookmarkRow

                required property double modelData

                width: bookmarkList.width
                height: 34

                onClicked: {
                    root.jumpToBookmark(bookmarkRow.modelData);
                    root.close();
                }

                contentItem: RowLayout {
                    spacing: DesignTokens.space8

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Line %1").arg(bookmarkRow.modelData + 1)
                        font.family: DesignTokens.fontMono
                        font.pixelSize: DesignTokens.fontSizeLabel
                        color: DesignTokens.textPrimary
                    }

                    ToolButton {
                        Accessible.name: qsTr("Delete bookmark at line %1").arg(bookmarkRow.modelData + 1)
                        onClicked: root.removeBookmark(bookmarkRow.modelData)

                        contentItem: Item {
                            implicitWidth: 16
                            implicitHeight: 16

                            Image {
                                id: delIcon

                                anchors.centerIn: parent
                                width: 16
                                height: 16
                                source: "qrc:/qt/qml/QLogg/Ui/assets/icons/delete.svg"
                                sourceSize: Qt.size(16, 16)
                                visible: false
                                Accessible.ignored: true
                            }

                            MultiEffect {
                                anchors.fill: delIcon
                                source: delIcon
                                colorization: 1.0
                                colorizationColor: DesignTokens.textSecondary
                                Accessible.ignored: true
                            }
                        }
                    }
                }
            }
        }
    }
}
