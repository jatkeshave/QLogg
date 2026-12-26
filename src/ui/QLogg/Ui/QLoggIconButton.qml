// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects

ToolButton {
    id: root

    property url iconSource: ""
    property color iconColor: DesignTokens.textSecondary
    property int iconSize: 16
    property real iconRotation: 0
    property bool circular: false
    property bool destructiveHover: false

    readonly property int boxSize: root.iconSize + DesignTokens.space12

    implicitWidth: root.boxSize
    implicitHeight: root.boxSize
    padding: 0
    hoverEnabled: true

    background: Rectangle {
        radius: root.circular ? DesignTokens.radiusPill : DesignTokens.radiusSm
        color: {
            if (!root.enabled) {
                return "transparent";
            }
            if (root.destructiveHover && (root.down || root.hovered)) {
                return DesignTokens.errorContainer;
            }
            if (root.down) {
                return DesignTokens.surfaceHighest;
            }
            return root.hovered ? DesignTokens.surfaceHigh : "transparent";
        }
        border.width: root.activeFocus ? 2 : 0
        border.color: DesignTokens.primary

        Behavior on color {
            ColorAnimation {
                duration: DesignTokens.motionFast
            }
        }
    }

    contentItem: Item {
        implicitWidth: root.iconSize
        implicitHeight: root.iconSize

        Image {
            id: iconImage

            anchors.centerIn: parent
            width: root.iconSize
            height: root.iconSize
            source: root.iconSource
            sourceSize: Qt.size(root.iconSize, root.iconSize)
            visible: false
            Accessible.ignored: true
        }

        MultiEffect {
            anchors.fill: iconImage
            rotation: root.iconRotation
            source: iconImage
            colorization: 1.0
            colorizationColor: {
                if (!root.enabled) {
                    return DesignTokens.outline;
                }
                if (root.destructiveHover && (root.down || root.hovered)) {
                    return DesignTokens.errorContainerFg;
                }
                return root.iconColor;
            }
            Accessible.ignored: true
        }
    }
}
