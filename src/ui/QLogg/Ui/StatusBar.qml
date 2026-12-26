// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root

    property int activeScreen: 0
    property string contextLeftText: ""
    property string contextRightText: ""
    property string fileSummary: ""
    property string lineCountText: qsTr("0 lines")
    property string cursorText: qsTr("Ln 1, Col 1")
    property string encodingText: "UTF-8"
    property string engineBadgeText: ""
    property bool engineFallbackActive: false
    property string warningText: ""
    property string tailCacheText: ""
    property bool followTail: false
    signal encodingSelected(string encodingName)

    implicitHeight: DesignTokens.statusBarHeight
    color: DesignTokens.surfaceLow

    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 1
        color: DesignTokens.outline
    }

    // Screen 0 (Main Log Viewer): 7-slot high-density status bar
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: DesignTokens.space12
        anchors.rightMargin: DesignTokens.space12
        spacing: 0
        visible: root.activeScreen === 0

        // Slot 1: path / file size (elided-middle flex)
        Text {
            Layout.fillWidth: true
            Layout.minimumWidth: 80
            text: root.fileSummary
            elide: Text.ElideMiddle
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            color: DesignTokens.textSecondary
            verticalAlignment: Text.AlignVCenter
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 14
            color: DesignTokens.outline
        }

        // Slot 2: lines (auto-sized with 120 px floor)
        Text {
            id: linesLabel

            Layout.minimumWidth: 120
            Layout.preferredWidth: Math.max(120, linesLabel.implicitWidth + 16)
            text: root.lineCountText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.family: DesignTokens.fontMono
            font.pixelSize: 11
            color: DesignTokens.textPrimary
            elide: Text.ElideRight
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 14
            color: DesignTokens.outline
        }

        // Slot 3: cursor (auto-sized with 132 px floor)
        Text {
            id: cursorLabel

            Layout.minimumWidth: 132
            Layout.preferredWidth: Math.max(132, cursorLabel.implicitWidth + 16)
            text: root.cursorText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.family: DesignTokens.fontMono
            font.pixelSize: 11
            color: DesignTokens.textPrimary
            elide: Text.ElideRight
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 14
            color: DesignTokens.outline
        }

        // Slot 4: encoding menu (104 px)
        Item {
            id: encodingSlot

            Layout.preferredWidth: 104
            Layout.fillHeight: true
            activeFocusOnTab: true

            Accessible.role: Accessible.ButtonMenu
            Accessible.name: qsTr("Encoding: %1").arg(root.encodingText)

            Rectangle {
                anchors.fill: parent
                color: encMouse.containsMouse ? DesignTokens.surfaceHigh : "transparent"
            }

            Text {
                anchors.centerIn: parent
                text: root.encodingText
                font.family: DesignTokens.fontUi
                font.pixelSize: 11
                font.weight: Font.Medium
                color: DesignTokens.secondary
                elide: Text.ElideRight
            }

            MouseArea {
                id: encMouse

                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: encodingMenu.open()
            }

            Keys.onReturnPressed: encodingMenu.open()
            Keys.onSpacePressed: encodingMenu.open()

            Menu {
                id: encodingMenu

                y: -implicitHeight

                Repeater {
                    model: ["UTF-8", "UTF-16LE", "UTF-16BE", "UTF-32LE", "UTF-32BE", "ISO-8859-1", "windows-1252", "Shift_JIS", "GB18030", "EUC-KR"]

                    delegate: MenuItem {
                        required property string modelData

                        text: modelData
                        onTriggered: root.encodingSelected(modelData)
                    }
                }
            }
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 14
            color: DesignTokens.outline
        }

        // Slot 5: active engine/fallback badge (168 px)
        Text {
            Layout.preferredWidth: 168
            text: root.engineBadgeText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.family: DesignTokens.fontUi
            font.pixelSize: 11
            font.weight: Font.Medium
            color: root.engineFallbackActive ? DesignTokens.severityWarn : DesignTokens.textSecondary
            elide: Text.ElideRight
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 14
            color: DesignTokens.outline
        }

        // Slot 6: regex-limit / oversized warning (96 px)
        Text {
            Layout.preferredWidth: 96
            text: root.warningText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.family: DesignTokens.fontUi
            font.pixelSize: 11
            font.weight: Font.Medium
            color: root.warningText.length > 0 ? DesignTokens.severityWarn : DesignTokens.textSecondary
            elide: Text.ElideRight
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 14
            color: DesignTokens.outline
        }

        // Slot 7: tail / cache (96 px)
        Text {
            Layout.preferredWidth: 96
            text: root.tailCacheText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.family: DesignTokens.fontMono
            font.pixelSize: 11
            font.weight: root.followTail ? Font.DemiBold : Font.Normal
            color: root.followTail ? DesignTokens.successContainerFg : DesignTokens.textSecondary
            elide: Text.ElideRight
        }
    }

    // Screens 1–4: Stitch-style contextual left/right status bar
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: DesignTokens.space16
        anchors.rightMargin: DesignTokens.space16
        spacing: DesignTokens.space16
        visible: root.activeScreen !== 0

        Text {
            Layout.fillWidth: true
            text: root.contextLeftText
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            color: DesignTokens.textSecondary
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }

        Text {
            text: root.contextRightText
            font.family: DesignTokens.fontMono
            font.pixelSize: 11
            color: DesignTokens.textSecondary
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }
    }
}
