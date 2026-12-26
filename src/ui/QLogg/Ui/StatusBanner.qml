// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import QtQuick.Layouts

Rectangle {
    id: root

    // severity: "info" | "warn" | "error"
    property string severity: "info"
    property string message: ""
    property string actionText: ""
    property bool dismissible: true
    signal actionTriggered
    signal dismissed

    readonly property color bgColor: {
        if (root.severity === "error") {
            return DesignTokens.bannerErrorBg;
        }
        if (root.severity === "warn") {
            return DesignTokens.bannerWarnBg;
        }
        return DesignTokens.bannerInfoBg;
    }

    readonly property color fgColor: {
        if (root.severity === "error") {
            return DesignTokens.bannerErrorFg;
        }
        if (root.severity === "warn") {
            return DesignTokens.bannerWarnFg;
        }
        return DesignTokens.bannerInfoFg;
    }

    implicitHeight: root.visible ? 36 : 0
    visible: root.message.length > 0
    color: root.bgColor

    Accessible.role: Accessible.AlertMessage
    Accessible.name: root.message

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: DesignTokens.space12
        anchors.rightMargin: DesignTokens.space8
        spacing: DesignTokens.space8

        Image {
            id: warnIcon

            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            source: "qrc:/qt/qml/QLogg/Ui/assets/icons/warning.svg"
            sourceSize: Qt.size(16, 16)
            visible: false
            Accessible.ignored: true
        }

        MultiEffect {
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            source: warnIcon
            colorization: 1.0
            colorizationColor: root.fgColor
            Accessible.ignored: true
        }

        Text {
            Layout.fillWidth: true
            text: root.message
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            color: root.fgColor
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }

        Button {
            visible: root.actionText.length > 0
            text: root.actionText
            flat: true
            onClicked: root.actionTriggered()
        }

        ToolButton {
            visible: root.dismissible
            onClicked: root.dismissed()
            Accessible.name: qsTr("Dismiss banner")

            contentItem: Item {
                implicitWidth: 16
                implicitHeight: 16

                Image {
                    id: closeIcon

                    anchors.centerIn: parent
                    width: 16
                    height: 16
                    source: "qrc:/qt/qml/QLogg/Ui/assets/icons/close.svg"
                    sourceSize: Qt.size(16, 16)
                    visible: false
                    Accessible.ignored: true
                }

                MultiEffect {
                    anchors.fill: closeIcon
                    source: closeIcon
                    colorization: 1.0
                    colorizationColor: root.fgColor
                    Accessible.ignored: true
                }
            }
        }
    }
}
