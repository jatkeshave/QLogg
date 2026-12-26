// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick

Rectangle {
    id: root

    property string text: ""
    property bool interactive: false
    property bool active: false
    // tone: "neutral" | "primary" | "secondary" | "info" | "warn" | "error" | "success"
    property string tone: "neutral"
    property bool pill: false
    property bool monospace: false
    property bool enabled: true
    signal clicked

    readonly property color resolvedBg: {
        if (root.interactive) {
            if (root.active) {
                if (root.tone === "secondary") {
                    return DesignTokens.secondary;
                }
                if (root.tone === "info") {
                    return DesignTokens.bannerInfoBg;
                }
                if (root.tone === "error") {
                    return DesignTokens.errorContainer;
                }
                if (root.tone === "warn") {
                    return DesignTokens.bannerWarnBg;
                }
                if (root.tone === "success") {
                    return DesignTokens.successContainer;
                }
                return DesignTokens.primary;
            }
            if (root.enabled && chipMouse.containsMouse) {
                return DesignTokens.surfaceHigh;
            }
            return DesignTokens.surfaceLowest;
        }
        if (root.tone === "primary") {
            return DesignTokens.surfaceVariant;
        }
        if (root.tone === "secondary") {
            return DesignTokens.secondaryContainer;
        }
        if (root.tone === "info") {
            return DesignTokens.bannerInfoBg;
        }
        if (root.tone === "warn") {
            return DesignTokens.bannerWarnBg;
        }
        if (root.tone === "error") {
            return DesignTokens.errorContainer;
        }
        if (root.tone === "success") {
            return DesignTokens.successContainer;
        }
        return DesignTokens.surfaceBase;
    }

    readonly property color resolvedFg: {
        if (root.interactive && !root.enabled) {
            return DesignTokens.textSecondary;
        }
        if (root.interactive) {
            if (root.active) {
                if (root.tone === "secondary") {
                    return DesignTokens.onSecondary;
                }
                if (root.tone === "info") {
                    return DesignTokens.bannerInfoFg;
                }
                if (root.tone === "error") {
                    return DesignTokens.errorContainerFg;
                }
                if (root.tone === "warn") {
                    return DesignTokens.bannerWarnFg;
                }
                if (root.tone === "success") {
                    return DesignTokens.successContainerFg;
                }
                return DesignTokens.onPrimary;
            }
            return chipMouse.containsMouse ? DesignTokens.textPrimary : DesignTokens.textSecondary;
        }
        if (root.tone === "primary") {
            return DesignTokens.primary;
        }
        if (root.tone === "secondary") {
            return DesignTokens.secondaryContainerFg;
        }
        if (root.tone === "info") {
            return DesignTokens.bannerInfoFg;
        }
        if (root.tone === "warn") {
            return DesignTokens.bannerWarnFg;
        }
        if (root.tone === "error") {
            return DesignTokens.errorContainerFg;
        }
        if (root.tone === "success") {
            return DesignTokens.successContainerFg;
        }
        return DesignTokens.textSecondary;
    }

    readonly property color resolvedBorder: {
        if (root.activeFocus) {
            return DesignTokens.primary;
        }
        if (!root.interactive) {
            return "transparent";
        }
        if (root.active) {
            if (root.tone === "secondary") {
                return DesignTokens.secondary;
            }
            if (root.tone === "info") {
                return DesignTokens.secondary;
            }
            if (root.tone === "error") {
                return DesignTokens.severityError;
            }
            if (root.tone === "warn") {
                return DesignTokens.severityWarn;
            }
            if (root.tone === "success") {
                return DesignTokens.liveBadgeBg;
            }
            return DesignTokens.primary;
        }
        return DesignTokens.outline;
    }

    implicitWidth: Math.max(root.interactive ? 32 : 24, chipLabel.implicitWidth + (root.pill ? DesignTokens.space20 : DesignTokens.space16))
    implicitHeight: root.interactive ? 28 : 22
    radius: root.pill ? DesignTokens.radiusPill : DesignTokens.radiusSm
    color: root.resolvedBg
    border.width: root.activeFocus ? 2 : (root.resolvedBorder === Qt.color("transparent") ? 0 : 1)
    border.color: root.resolvedBorder
    activeFocusOnTab: root.interactive && root.enabled

    Accessible.role: root.interactive ? Accessible.Button : Accessible.StaticText
    Accessible.name: root.text
    Accessible.checkable: root.interactive
    Accessible.checked: root.active

    Behavior on color {
        ColorAnimation {
            duration: DesignTokens.motionFast
        }
    }

    Keys.onReturnPressed: {
        if (root.interactive && root.enabled) {
            root.clicked();
        }
    }
    Keys.onEnterPressed: {
        if (root.interactive && root.enabled) {
            root.clicked();
        }
    }
    Keys.onSpacePressed: {
        if (root.interactive && root.enabled) {
            root.clicked();
        }
    }

    Text {
        id: chipLabel

        anchors.centerIn: parent
        text: root.text
        font.family: root.monospace ? DesignTokens.fontMono : DesignTokens.fontUi
        font.pixelSize: root.monospace ? DesignTokens.fontSizeMonoSm : DesignTokens.fontSizeLabel
        font.weight: root.active ? Font.DemiBold : Font.Medium
        color: root.resolvedFg
        Accessible.ignored: true
    }

    MouseArea {
        id: chipMouse

        anchors.fill: parent
        enabled: root.interactive && root.enabled
        hoverEnabled: root.interactive
        cursorShape: root.interactive && root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: root.clicked()
    }
}
