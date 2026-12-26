// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import QtQuick.Layouts

Button {
    id: root

    // variant: "primary" | "secondary" | "tonal" | "outlined" | "ghost" | "danger"
    property string variant: "outlined"
    property url iconSource: ""
    property bool hasIconTint: false
    property color iconTint: DesignTokens.textPrimary
    property bool trailingIcon: false
    property bool pill: false
    property bool active: false
    property bool compact: false
    property bool monospace: false

    readonly property bool hasIcon: root.iconSource.toString().length > 0
    readonly property int iconSize: root.compact ? 16 : 18

    readonly property color resolvedBg: {
        if (!root.enabled) {
            return root.variant === "ghost" ? "transparent" : DesignTokens.surfaceBase;
        }
        if (root.variant === "primary") {
            return root.down || root.hovered ? DesignTokens.primaryContainer : DesignTokens.primary;
        }
        if (root.variant === "secondary") {
            return root.down ? DesignTokens.tertiary : (root.hovered ? DesignTokens.tertiary : DesignTokens.secondary);
        }
        if (root.variant === "tonal") {
            if (root.active || root.checked) {
                return root.down || root.hovered ? DesignTokens.secondaryContainer : DesignTokens.bannerInfoBg;
            }
            return root.down ? DesignTokens.surfaceHighest : (root.hovered ? DesignTokens.surfaceHighest : DesignTokens.surfaceHigh);
        }
        if (root.variant === "danger") {
            return root.down || root.hovered ? DesignTokens.errorContainer : "transparent";
        }
        if (root.variant === "ghost") {
            if (root.active || root.checked) {
                return root.hovered ? DesignTokens.surfaceHighest : DesignTokens.surfaceHigh;
            }
            return root.down ? DesignTokens.surfaceHighest : (root.hovered ? DesignTokens.surfaceHigh : "transparent");
        }
        // outlined
        if (root.active || root.checked) {
            return root.hovered ? DesignTokens.surfaceHighest : DesignTokens.surfaceHigh;
        }
        return root.down ? DesignTokens.surfaceHighest : (root.hovered ? DesignTokens.surfaceLow : DesignTokens.surfaceLowest);
    }

    readonly property color resolvedFg: {
        if (!root.enabled) {
            return DesignTokens.textSecondary;
        }
        if (root.variant === "primary") {
            return root.down || root.hovered ? DesignTokens.primaryContainerFg : DesignTokens.onPrimary;
        }
        if (root.variant === "secondary") {
            return DesignTokens.onSecondary;
        }
        if (root.variant === "tonal") {
            return (root.active || root.checked) ? DesignTokens.bannerInfoFg : DesignTokens.textPrimary;
        }
        if (root.variant === "danger") {
            return root.down || root.hovered ? DesignTokens.errorContainerFg : DesignTokens.error;
        }
        if (root.variant === "ghost" && (root.active || root.checked)) {
            return DesignTokens.secondary;
        }
        return DesignTokens.textPrimary;
    }

    readonly property color resolvedBorder: {
        if (root.activeFocus) {
            return DesignTokens.primary;
        }
        if (!root.enabled) {
            return root.variant === "ghost" ? "transparent" : DesignTokens.outline;
        }
        if (root.variant === "primary") {
            return root.down || root.hovered ? DesignTokens.primaryContainer : DesignTokens.primary;
        }
        if (root.variant === "secondary") {
            return root.down || root.hovered ? DesignTokens.tertiary : DesignTokens.secondary;
        }
        if (root.variant === "tonal") {
            return (root.active || root.checked) ? DesignTokens.secondary : "transparent";
        }
        if (root.variant === "danger") {
            return DesignTokens.error;
        }
        if (root.variant === "ghost") {
            return "transparent";
        }
        // outlined
        return (root.active || root.checked) ? DesignTokens.primary : DesignTokens.outline;
    }

    readonly property color effectiveIconColor: root.hasIconTint && root.enabled ? root.iconTint : root.resolvedFg

    implicitHeight: root.compact ? 30 : 34
    implicitWidth: Math.max(root.compact ? 40 : 64, contentRow.implicitWidth + root.leftPadding + root.rightPadding)
    leftPadding: root.compact ? DesignTokens.space12 : DesignTokens.space16
    rightPadding: root.compact ? DesignTokens.space12 : DesignTokens.space16
    topPadding: 0
    bottomPadding: 0
    hoverEnabled: true

    background: Rectangle {
        radius: root.pill ? DesignTokens.radiusPill : DesignTokens.radiusMd
        color: root.resolvedBg
        border.width: root.activeFocus ? 2 : (root.resolvedBorder === Qt.color("transparent") ? 0 : 1)
        border.color: root.resolvedBorder

        Behavior on color {
            ColorAnimation {
                duration: DesignTokens.motionFast
            }
        }
    }

    contentItem: RowLayout {
        id: contentRow

        spacing: DesignTokens.space8

        Item {
            visible: root.hasIcon && !root.trailingIcon
            Layout.preferredWidth: root.iconSize
            Layout.preferredHeight: root.iconSize
            Layout.alignment: Qt.AlignVCenter

            Image {
                id: leadingImg

                anchors.fill: parent
                source: root.hasIcon && !root.trailingIcon ? root.iconSource : ""
                sourceSize: Qt.size(root.iconSize, root.iconSize)
                visible: false
                Accessible.ignored: true
            }

            MultiEffect {
                anchors.fill: leadingImg
                source: leadingImg
                colorization: 1.0
                colorizationColor: root.effectiveIconColor
                Accessible.ignored: true
            }
        }

        Text {
            visible: root.text.length > 0
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            text: root.text
            font.family: root.monospace ? DesignTokens.fontMono : DesignTokens.fontUi
            font.pixelSize: root.compact ? DesignTokens.fontSizeLabel : DesignTokens.fontSizeBody
            font.weight: root.monospace ? Font.Normal : Font.Medium
            color: root.resolvedFg
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            Accessible.ignored: true
        }

        Item {
            visible: root.hasIcon && root.trailingIcon
            Layout.preferredWidth: root.iconSize
            Layout.preferredHeight: root.iconSize
            Layout.alignment: Qt.AlignVCenter

            Image {
                id: trailingImg

                anchors.fill: parent
                source: root.hasIcon && root.trailingIcon ? root.iconSource : ""
                sourceSize: Qt.size(root.iconSize, root.iconSize)
                visible: false
                Accessible.ignored: true
            }

            MultiEffect {
                anchors.fill: trailingImg
                source: trailingImg
                colorization: 1.0
                colorizationColor: root.effectiveIconColor
                Accessible.ignored: true
            }
        }
    }
}
