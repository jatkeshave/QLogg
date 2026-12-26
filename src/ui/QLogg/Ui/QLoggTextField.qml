// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects

TextField {
    id: root

    property url leadingIcon: ""
    property bool invalid: false
    property bool pill: false
    property bool monospace: false
    property bool compact: false

    readonly property bool hasLeadingIcon: root.leadingIcon.toString().length > 0

    implicitHeight: root.compact ? 30 : 34
    leftPadding: root.hasLeadingIcon ? 36 : DesignTokens.space12
    rightPadding: DesignTokens.space12
    topPadding: 0
    bottomPadding: 0
    selectByMouse: true
    verticalAlignment: TextInput.AlignVCenter
    font.family: root.monospace ? DesignTokens.fontMono : DesignTokens.fontUi
    font.pixelSize: root.monospace ? DesignTokens.fontSizeMonoSm : DesignTokens.fontSizeBody
    color: DesignTokens.textPrimary
    placeholderTextColor: DesignTokens.textSecondary
    selectionColor: DesignTokens.secondary
    selectedTextColor: DesignTokens.onSecondary

    background: Rectangle {
        radius: root.pill ? DesignTokens.radiusPill : DesignTokens.radiusMd
        color: root.enabled ? DesignTokens.surfaceLowest : DesignTokens.surfaceBase
        border.width: root.activeFocus || root.invalid ? 2 : 1
        border.color: {
            if (root.invalid) {
                return DesignTokens.severityError;
            }
            return root.activeFocus ? DesignTokens.primary : DesignTokens.outline;
        }

        Item {
            visible: root.hasLeadingIcon
            x: DesignTokens.space12
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16

            Image {
                id: iconImg

                anchors.fill: parent
                source: root.hasLeadingIcon ? root.leadingIcon : ""
                sourceSize: Qt.size(16, 16)
                visible: false
                Accessible.ignored: true
            }

            MultiEffect {
                anchors.fill: iconImg
                source: iconImg
                colorization: 1.0
                colorizationColor: root.activeFocus ? DesignTokens.primary : DesignTokens.textSecondary
                Accessible.ignored: true
            }
        }
    }
}
