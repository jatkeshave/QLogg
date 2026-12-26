// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import QtQuick.Layouts

Rectangle {
    id: root

    property int activeScreen: 0
    property bool liveActive: false
    signal screenSelected(int screenIndex)

    implicitWidth: DesignTokens.railWidth
    color: DesignTokens.surfaceLow

    readonly property var navItems: [
        {
            index: 0,
            label: qsTr("Logs"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/logs.svg"
        },
        {
            index: 1,
            label: qsTr("Highlight"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/highlight.svg"
        },
        {
            index: 2,
            label: qsTr("Scratch"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/scratchpad.svg"
        },
        {
            index: 3,
            label: qsTr("Filters"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/filters.svg"
        },
        {
            index: 4,
            label: qsTr("Settings"),
            icon: "qrc:/qt/qml/QLogg/Ui/assets/icons/settings.svg"
        }
    ]

    Rectangle {
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: 1
        color: DesignTokens.outline
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.topMargin: DesignTokens.space12
        anchors.bottomMargin: DesignTokens.space12
        spacing: DesignTokens.space8

        // Brand mark
        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 36
            Layout.preferredHeight: 36
            radius: DesignTokens.radiusMd
            color: DesignTokens.secondary

            Text {
                anchors.centerIn: parent
                text: "QL"
                font.family: DesignTokens.fontDisplay
                font.pixelSize: 14
                font.weight: Font.Bold
                color: DesignTokens.onSecondary
                Accessible.ignored: true
            }
        }

        // LIVE badge when active tab is following tail
        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 44
            Layout.preferredHeight: 18
            radius: DesignTokens.radiusPill
            color: DesignTokens.liveBadgeBg
            visible: root.liveActive

            Text {
                anchors.centerIn: parent
                text: qsTr("LIVE")
                font.family: DesignTokens.fontUi
                font.pixelSize: 10
                font.weight: Font.Bold
                color: DesignTokens.liveBadgeFg
            }

            Accessible.role: Accessible.Indicator
            Accessible.name: qsTr("Live tail active")
        }

        Item {
            Layout.preferredHeight: DesignTokens.space4
        }

        Repeater {
            model: root.navItems

            delegate: Item {
                id: navButton

                required property var modelData
                readonly property bool isSelected: root.activeScreen === modelData.index

                Layout.fillWidth: true
                Layout.preferredHeight: 54
                activeFocusOnTab: true

                Accessible.role: Accessible.PageTab
                Accessible.name: navButton.modelData.label

                Keys.onReturnPressed: root.screenSelected(navButton.modelData.index)
                Keys.onEnterPressed: root.screenSelected(navButton.modelData.index)
                Keys.onSpacePressed: root.screenSelected(navButton.modelData.index)

                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    width: 48
                    height: 30
                    radius: DesignTokens.radiusPill
                    color: navButton.isSelected ? DesignTokens.surfaceHighest : (navArea.containsMouse ? DesignTokens.surfaceHigh : "transparent")

                    Behavior on color {
                        ColorAnimation {
                            duration: DesignTokens.motionFast
                        }
                    }

                    Image {
                        id: navIcon

                        anchors.centerIn: parent
                        width: 20
                        height: 20
                        source: navButton.modelData.icon
                        sourceSize: Qt.size(20, 20)
                        visible: false
                        Accessible.ignored: true
                    }

                    MultiEffect {
                        anchors.fill: navIcon
                        source: navIcon
                        colorization: 1.0
                        colorizationColor: navButton.isSelected ? DesignTokens.secondary : DesignTokens.textSecondary
                        Accessible.ignored: true
                    }
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 2
                    text: navButton.modelData.label
                    font.family: DesignTokens.fontUi
                    font.pixelSize: 10
                    font.weight: navButton.isSelected ? Font.DemiBold : Font.Medium
                    color: navButton.isSelected ? DesignTokens.textPrimary : DesignTokens.textSecondary
                    Accessible.ignored: true
                }

                MouseArea {
                    id: navArea

                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.screenSelected(navButton.modelData.index)
                }

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: DesignTokens.radiusSm
                    color: "transparent"
                    border.width: navButton.activeFocus ? 2 : 0
                    border.color: DesignTokens.secondary
                    Accessible.ignored: true
                }
            }
        }

        Item {
            Layout.fillHeight: true
        }

        // Theme toggle button at bottom of rail
        Item {
            id: themeToggle

            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 44
            Layout.preferredHeight: 32
            activeFocusOnTab: true

            Accessible.role: Accessible.Button
            Accessible.name: DesignTokens.isDark ? qsTr("Switch to light theme") : qsTr("Switch to dark theme")

            Rectangle {
                anchors.fill: parent
                radius: DesignTokens.radiusSm
                color: themeMouse.containsMouse ? DesignTokens.surfaceHigh : "transparent"
                border.width: themeToggle.activeFocus ? 2 : 1
                border.color: themeToggle.activeFocus ? DesignTokens.secondary : DesignTokens.outline
            }

            Text {
                anchors.centerIn: parent
                text: DesignTokens.isDark ? qsTr("LT") : qsTr("DK")
                font.family: DesignTokens.fontUi
                font.pixelSize: 11
                font.weight: Font.Medium
                color: DesignTokens.textSecondary
                Accessible.ignored: true
            }

            MouseArea {
                id: themeMouse

                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: DesignTokens.isDark = !DesignTokens.isDark
            }

            Keys.onReturnPressed: DesignTokens.isDark = !DesignTokens.isDark
            Keys.onEnterPressed: DesignTokens.isDark = !DesignTokens.isDark
            Keys.onSpacePressed: DesignTokens.isDark = !DesignTokens.isDark
        }
    }
}
