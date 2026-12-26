// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Effects
import QtQuick.Layouts
import QLogg.App

Rectangle {
    id: root

    readonly property var ruleSets: HighlightersController.ruleSets
    readonly property var rules: HighlightersController.activeSetRules
    readonly property var previewLines: HighlightersController.previewLines
    readonly property int activeSetIndex: HighlightersController.activeSetIndex
    readonly property bool hasActiveSet: root.activeSetIndex >= 0 && root.activeSetIndex < root.ruleSets.length

    // Rule table column widths (px)
    readonly property int colOrder: 32
    readonly property int colEnabled: 46
    readonly property int colScope: 96
    readonly property int colMode: 72
    readonly property int colColor: 108
    readonly property int colActions: 90

    color: DesignTokens.surface

    function escapeHtml(value) {
        return value.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;").replace(/ /g, "&nbsp;");
    }

    // Builds rich text for one preview line. Later spans win on overlap.
    function previewHtml(line) {
        if (!line) {
            return "";
        }
        const text = line.text !== undefined && line.text !== null ? String(line.text) : "";
        const n = text.length;
        const fg = new Array(n).fill("");
        const bg = new Array(n).fill("");
        const spans = line.spans ? line.spans : [];
        for (let s = 0; s < spans.length; ++s) {
            const span = spans[s];
            const start = Math.max(0, Number(span.start));
            const end = Math.min(n, start + Math.max(0, Number(span.length)));
            const spanFg = span.fg !== undefined && span.fg !== null ? String(span.fg) : "";
            const spanBg = span.bg !== undefined && span.bg !== null ? String(span.bg) : "";
            for (let k = start; k < end; ++k) {
                if (spanFg.length > 0) {
                    fg[k] = spanFg;
                }
                if (spanBg.length > 0) {
                    bg[k] = spanBg;
                }
            }
        }
        let html = "";
        let i = 0;
        while (i < n) {
            let j = i + 1;
            while (j < n && fg[j] === fg[i] && bg[j] === bg[i]) {
                ++j;
            }
            const segment = root.escapeHtml(text.substring(i, j));
            if (fg[i].length > 0 || bg[i].length > 0) {
                let style = "";
                if (fg[i].length > 0) {
                    style += "color:" + fg[i] + ";";
                }
                if (bg[i].length > 0) {
                    style += "background-color:" + bg[i] + ";";
                }
                html += "<span style=\"" + style + "\">" + segment + "</span>";
            } else {
                html += segment;
            }
            i = j;
        }
        return html;
    }

    function setRuleField(row, key, value) {
        const fields = {};
        fields[key] = value;
        HighlightersController.updateRule(row, fields);
    }

    function isHexColor(value) {
        return /^#[0-9A-Fa-f]{6}$/.test(value);
    }

    component ActionButton: Button {
        id: btnRoot

        property bool primary: false

        implicitHeight: 30
        implicitWidth: Math.max(64, btnLabel.implicitWidth + DesignTokens.space24)
        leftPadding: DesignTokens.space12
        rightPadding: DesignTokens.space12
        hoverEnabled: true

        background: Rectangle {
            radius: DesignTokens.radiusSm
            color: {
                if (!btnRoot.enabled) {
                    return DesignTokens.surfaceBase;
                }
                if (btnRoot.primary) {
                    return btnRoot.down ? DesignTokens.secondary : DesignTokens.primary;
                }
                if (btnRoot.down) {
                    return DesignTokens.surfaceHighest;
                }
                return btnRoot.hovered ? DesignTokens.surfaceHigh : DesignTokens.surface;
            }
            border.width: btnRoot.activeFocus ? 2 : 1
            border.color: {
                if (btnRoot.activeFocus) {
                    return DesignTokens.secondary;
                }
                if (!btnRoot.enabled) {
                    return DesignTokens.outline;
                }
                return btnRoot.primary ? DesignTokens.primary : DesignTokens.outline;
            }
        }

        contentItem: Text {
            id: btnLabel

            text: btnRoot.text
            font.family: DesignTokens.fontUi
            font.pixelSize: DesignTokens.fontSizeLabel
            font.weight: Font.Medium
            color: {
                if (!btnRoot.enabled) {
                    return DesignTokens.textSecondary;
                }
                return btnRoot.primary ? DesignTokens.onPrimary : DesignTokens.textPrimary;
            }
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    component ToggleChip: Button {
        id: chipRoot

        property bool active: false

        implicitHeight: 26
        implicitWidth: Math.max(34, chipLabel.implicitWidth + DesignTokens.space16)
        leftPadding: DesignTokens.space8
        rightPadding: DesignTokens.space8
        hoverEnabled: true
        Accessible.checkable: true
        Accessible.checked: chipRoot.active

        background: Rectangle {
            radius: DesignTokens.radiusSm
            color: {
                if (chipRoot.active) {
                    return chipRoot.enabled ? DesignTokens.secondary : DesignTokens.surfaceHighest;
                }
                return chipRoot.hovered ? DesignTokens.surfaceHigh : DesignTokens.surface;
            }
            border.width: chipRoot.activeFocus ? 2 : 1
            border.color: chipRoot.activeFocus ? DesignTokens.primary : (chipRoot.active ? DesignTokens.secondary : DesignTokens.outline)
        }

        contentItem: Text {
            id: chipLabel

            text: chipRoot.text
            font.family: DesignTokens.fontMono
            font.pixelSize: 11
            font.weight: chipRoot.active ? Font.DemiBold : Font.Normal
            color: chipRoot.active ? DesignTokens.onSecondary : DesignTokens.textSecondary
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component IconButton: ToolButton {
        id: iconBtn

        property url iconSource: ""
        property color iconColor: DesignTokens.textSecondary

        implicitWidth: 28
        implicitHeight: 28
        hoverEnabled: true

        background: Rectangle {
            radius: DesignTokens.radiusSm
            color: iconBtn.down ? DesignTokens.surfaceHighest : (iconBtn.hovered && iconBtn.enabled ? DesignTokens.surfaceHigh : "transparent")
            border.width: iconBtn.activeFocus ? 2 : 0
            border.color: DesignTokens.secondary
        }

        contentItem: Item {
            implicitWidth: 16
            implicitHeight: 16

            Image {
                id: iconImage

                anchors.centerIn: parent
                width: 16
                height: 16
                source: iconBtn.iconSource
                sourceSize: Qt.size(16, 16)
                visible: false
                Accessible.ignored: true
            }

            MultiEffect {
                anchors.fill: iconImage
                source: iconImage
                colorization: 1.0
                colorizationColor: iconBtn.enabled ? iconBtn.iconColor : DesignTokens.outline
                Accessible.ignored: true
            }
        }
    }

    component FieldInput: TextField {
        id: fieldRoot

        property bool invalid: false

        implicitHeight: 28
        leftPadding: DesignTokens.space8
        rightPadding: DesignTokens.space8
        selectByMouse: true
        font.family: DesignTokens.fontMono
        font.pixelSize: DesignTokens.fontSizeLabel
        color: DesignTokens.textPrimary
        placeholderTextColor: DesignTokens.textSecondary
        selectionColor: DesignTokens.secondary
        selectedTextColor: DesignTokens.onSecondary

        background: Rectangle {
            radius: DesignTokens.radiusSm
            color: fieldRoot.enabled ? DesignTokens.surface : DesignTokens.surfaceBase
            border.width: fieldRoot.activeFocus || fieldRoot.invalid ? 2 : 1
            border.color: {
                if (fieldRoot.invalid) {
                    return DesignTokens.severityError;
                }
                return fieldRoot.activeFocus ? DesignTokens.secondary : DesignTokens.outline;
            }
        }
    }

    component HeaderCell: Text {
        font.family: DesignTokens.fontUi
        font.pixelSize: DesignTokens.fontSizeLabel
        font.weight: Font.DemiBold
        color: DesignTokens.textSecondary
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // 280 px rule-sets sidebar
        Rectangle {
            Layout.preferredWidth: 280
            Layout.minimumWidth: 280
            Layout.maximumWidth: 280
            Layout.fillHeight: true
            color: DesignTokens.surfaceLow

            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                width: 1
                color: DesignTokens.outline
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: DesignTokens.space16
                spacing: DesignTokens.space12

                Text {
                    id: ruleSetsHeading

                    Layout.fillWidth: true
                    text: qsTr("Rule Sets")
                    font.family: DesignTokens.fontDisplay
                    font.pixelSize: DesignTokens.fontSizeHeadline
                    font.weight: DesignTokens.fontWeightHeadline
                    color: DesignTokens.textPrimary
                    Accessible.role: Accessible.StaticText
                    Accessible.name: ruleSetsHeading.text
                }

                Text {
                    Layout.fillWidth: true
                    text: qsTr("Max %1 sets · %2 rules/set · %3 B/pattern").arg(HighlightersController.maxRuleSets).arg(HighlightersController.maxRulesPerSet).arg(HighlightersController.maxPatternBytes)
                    font.family: DesignTokens.fontUi
                    font.pixelSize: DesignTokens.fontSizeLabel
                    color: DesignTokens.textSecondary
                    wrapMode: Text.WordWrap
                }

                ListView {
                    id: setList

                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: DesignTokens.space4
                    model: root.ruleSets
                    boundsBehavior: Flickable.StopAtBounds
                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("Highlighter rule sets")

                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }

                    delegate: Item {
                        id: setItem

                        required property var modelData
                        required property int index
                        readonly property string setName: setItem.modelData ? String(setItem.modelData.name) : ""
                        readonly property int ruleCount: setItem.modelData ? Number(setItem.modelData.ruleCount) : 0
                        readonly property bool isSelected: setItem.index === root.activeSetIndex

                        width: setList.width
                        height: 44
                        activeFocusOnTab: true

                        Accessible.role: Accessible.ListItem
                        Accessible.name: qsTr("%1, %2 of %3 rules").arg(setItem.setName).arg(setItem.ruleCount).arg(HighlightersController.maxRulesPerSet)
                        Accessible.selected: setItem.isSelected

                        Keys.onReturnPressed: HighlightersController.selectSet(setItem.index)
                        Keys.onEnterPressed: HighlightersController.selectSet(setItem.index)
                        Keys.onSpacePressed: HighlightersController.selectSet(setItem.index)

                        Rectangle {
                            anchors.fill: parent
                            radius: DesignTokens.radiusMd
                            color: setItem.isSelected ? DesignTokens.surfaceHighest : (setMouse.containsMouse ? DesignTokens.surfaceHigh : "transparent")
                            border.width: setItem.activeFocus ? 2 : (setItem.isSelected ? 1 : 0)
                            border.color: setItem.activeFocus ? DesignTokens.secondary : DesignTokens.outline
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: DesignTokens.space12
                            anchors.rightMargin: DesignTokens.space12
                            spacing: DesignTokens.space8

                            Text {
                                Layout.fillWidth: true
                                text: setItem.setName
                                font.family: DesignTokens.fontUi
                                font.pixelSize: DesignTokens.fontSizeBody
                                font.weight: setItem.isSelected ? Font.DemiBold : Font.Medium
                                color: setItem.isSelected ? DesignTokens.primary : DesignTokens.textPrimary
                                elide: Text.ElideRight
                                Accessible.ignored: true
                            }

                            Text {
                                text: qsTr("%1 / %2").arg(setItem.ruleCount).arg(HighlightersController.maxRulesPerSet)
                                font.family: DesignTokens.fontMono
                                font.pixelSize: 11
                                color: DesignTokens.textSecondary
                                Accessible.ignored: true
                            }
                        }

                        MouseArea {
                            id: setMouse

                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: HighlightersController.selectSet(setItem.index)
                        }
                    }
                }

                ActionButton {
                    Layout.fillWidth: true
                    text: qsTr("+ New Rule Set")
                    primary: true
                    enabled: root.ruleSets.length < HighlightersController.maxRuleSets
                    Accessible.name: qsTr("Create a new highlighter rule set")
                    onClicked: newSetDialog.open()
                }

                ActionButton {
                    Layout.fillWidth: true
                    text: qsTr("Delete Rule Set")
                    enabled: root.hasActiveSet
                    Accessible.name: qsTr("Delete the selected rule set")
                    onClicked: deleteSetDialog.open()
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: DesignTokens.space8

                    ActionButton {
                        Layout.fillWidth: true
                        text: qsTr("Import JSON")
                        Accessible.name: qsTr("Import rule sets from a JSON file up to 1 MiB")
                        onClicked: importDialog.open()
                    }

                    ActionButton {
                        Layout.fillWidth: true
                        text: qsTr("Export JSON")
                        enabled: root.ruleSets.length > 0
                        Accessible.name: qsTr("Export rule sets to a JSON file")
                        onClicked: exportDialog.open()
                    }
                }

                Text {
                    Layout.fillWidth: true
                    text: qsTr("Import cap: 1 MiB · schemaVersion: 1")
                    font.family: DesignTokens.fontUi
                    font.pixelSize: 11
                    color: DesignTokens.textSecondary
                    horizontalAlignment: Text.AlignHCenter
                }
            }
        }

        // Rule editor content pane
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            StatusBanner {
                Layout.fillWidth: true
                severity: "error"
                message: HighlightersController.validationError
                dismissible: true
                onDismissed: HighlightersController.clearValidationError()
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: DesignTokens.space20
                spacing: DesignTokens.space16

                // Header with active set name and actions
                RowLayout {
                    Layout.fillWidth: true
                    spacing: DesignTokens.space8

                    Text {
                        id: activeSetHeading

                        Layout.fillWidth: true
                        text: root.hasActiveSet ? HighlightersController.activeSetName : qsTr("No rule set selected")
                        font.family: DesignTokens.fontDisplay
                        font.pixelSize: DesignTokens.fontSizeDisplay
                        font.weight: DesignTokens.fontWeightDisplay
                        color: DesignTokens.textPrimary
                        elide: Text.ElideRight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: activeSetHeading.text
                    }

                    Rectangle {
                        visible: HighlightersController.dirty
                        implicitWidth: dirtyText.implicitWidth + DesignTokens.space16
                        implicitHeight: 22
                        radius: DesignTokens.radiusPill
                        color: DesignTokens.bannerWarnBg
                        Accessible.role: Accessible.Indicator
                        Accessible.name: dirtyText.text

                        Text {
                            id: dirtyText

                            anchors.centerIn: parent
                            text: qsTr("Unsaved changes")
                            font.family: DesignTokens.fontUi
                            font.pixelSize: 11
                            font.weight: Font.Medium
                            color: DesignTokens.bannerWarnFg
                            Accessible.ignored: true
                        }
                    }

                    ActionButton {
                        text: qsTr("Rename")
                        enabled: root.hasActiveSet
                        Accessible.name: qsTr("Rename the selected rule set")
                        onClicked: renameSetDialog.open()
                    }

                    ActionButton {
                        text: qsTr("+ Add Rule")
                        enabled: root.hasActiveSet && root.rules.length < HighlightersController.maxRulesPerSet
                        Accessible.name: qsTr("Add a highlighter rule")
                        onClicked: HighlightersController.addRule()
                    }

                    ActionButton {
                        text: qsTr("Save Rule Set")
                        primary: true
                        enabled: root.hasActiveSet
                        Accessible.name: qsTr("Save and apply the rule set to open tabs")
                        onClicked: {
                            root.forceActiveFocus();
                            HighlightersController.saveRuleSet();
                        }
                    }
                }

                // Ordered rule table
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 160
                    radius: DesignTokens.radiusMd
                    color: DesignTokens.surfaceLow
                    border.width: 1
                    border.color: DesignTokens.outline
                    clip: true

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 1
                        spacing: 0

                        // Table header
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 36
                            color: DesignTokens.surfaceBase

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: DesignTokens.space12
                                anchors.rightMargin: DesignTokens.space12
                                spacing: DesignTokens.space8

                                HeaderCell {
                                    Layout.preferredWidth: root.colOrder
                                    text: qsTr("Order")
                                }

                                HeaderCell {
                                    Layout.preferredWidth: root.colEnabled
                                    text: qsTr("Enabled")
                                }

                                HeaderCell {
                                    Layout.preferredWidth: root.colScope
                                    text: qsTr("Scope")
                                }

                                HeaderCell {
                                    Layout.fillWidth: true
                                    text: qsTr("Pattern (libpcre2-8 / literal)")
                                }

                                HeaderCell {
                                    Layout.preferredWidth: root.colMode
                                    text: qsTr("Mode")
                                }

                                HeaderCell {
                                    Layout.preferredWidth: root.colColor
                                    text: qsTr("Foreground")
                                }

                                HeaderCell {
                                    Layout.preferredWidth: root.colColor
                                    text: qsTr("Background")
                                }

                                HeaderCell {
                                    Layout.preferredWidth: root.colActions
                                    text: qsTr("Actions")
                                }
                            }

                            Rectangle {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                color: DesignTokens.outline
                            }
                        }

                        ListView {
                            id: ruleList

                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: root.rules
                            boundsBehavior: Flickable.StopAtBounds
                            Accessible.role: Accessible.Table
                            Accessible.name: qsTr("Ordered highlighter rules")

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }

                            delegate: Rectangle {
                                id: ruleRow

                                required property var modelData
                                required property int index
                                readonly property bool ruleEnabled: ruleRow.modelData ? Boolean(ruleRow.modelData.enabled) : false
                                readonly property string rulePattern: ruleRow.modelData && ruleRow.modelData.pattern !== undefined && ruleRow.modelData.pattern !== null ? String(ruleRow.modelData.pattern) : ""
                                readonly property bool ruleIsRegex: ruleRow.modelData ? Boolean(ruleRow.modelData.isRegex) : false
                                readonly property bool ruleCaseSensitive: ruleRow.modelData ? Boolean(ruleRow.modelData.caseSensitive) : false
                                readonly property string ruleScope: ruleRow.modelData && ruleRow.modelData.scope !== undefined && ruleRow.modelData.scope !== null ? String(ruleRow.modelData.scope) : "MatchSpan"
                                readonly property string ruleFg: ruleRow.modelData && ruleRow.modelData.fgColor !== undefined && ruleRow.modelData.fgColor !== null ? String(ruleRow.modelData.fgColor) : ""
                                readonly property string ruleBg: ruleRow.modelData && ruleRow.modelData.bgColor !== undefined && ruleRow.modelData.bgColor !== null ? String(ruleRow.modelData.bgColor) : ""

                                width: ruleList.width
                                height: 48
                                color: ruleRow.index % 2 === 0 ? DesignTokens.surfaceLow : DesignTokens.surface

                                Accessible.role: Accessible.Row
                                Accessible.name: qsTr("Rule %1: %2").arg(ruleRow.index + 1).arg(ruleRow.rulePattern)

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: DesignTokens.space12
                                    anchors.rightMargin: DesignTokens.space12
                                    spacing: DesignTokens.space8

                                    Text {
                                        Layout.preferredWidth: root.colOrder
                                        text: String(ruleRow.index + 1)
                                        font.family: DesignTokens.fontMono
                                        font.pixelSize: DesignTokens.fontSizeLabel
                                        color: DesignTokens.textSecondary
                                        Accessible.ignored: true
                                    }

                                    Item {
                                        Layout.preferredWidth: root.colEnabled
                                        Layout.fillHeight: true

                                        ToggleChip {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: ruleRow.ruleEnabled ? qsTr("On") : qsTr("Off")
                                            active: ruleRow.ruleEnabled
                                            Accessible.name: qsTr("Rule %1 enabled").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "enabled", !ruleRow.ruleEnabled)
                                        }
                                    }

                                    RowLayout {
                                        Layout.preferredWidth: root.colScope
                                        spacing: 2

                                        ToggleChip {
                                            text: qsTr("Line")
                                            active: ruleRow.ruleScope === "WholeLine"
                                            Accessible.name: qsTr("Rule %1 scope: whole line").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "scope", "WholeLine")
                                        }

                                        ToggleChip {
                                            text: qsTr("Span")
                                            active: ruleRow.ruleScope === "MatchSpan"
                                            Accessible.name: qsTr("Rule %1 scope: match span").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "scope", "MatchSpan")
                                        }
                                    }

                                    FieldInput {
                                        id: patternField

                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 120
                                        text: ruleRow.rulePattern
                                        maximumLength: HighlightersController.maxPatternBytes
                                        placeholderText: ruleRow.ruleIsRegex ? qsTr("Regular expression") : qsTr("Substring")
                                        invalid: patternField.text.length === 0
                                        Accessible.name: qsTr("Rule %1 pattern").arg(ruleRow.index + 1)
                                        onEditingFinished: {
                                            if (patternField.text !== ruleRow.rulePattern) {
                                                root.setRuleField(ruleRow.index, "pattern", patternField.text);
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.preferredWidth: root.colMode
                                        spacing: 2

                                        ToggleChip {
                                            text: ".*"
                                            active: ruleRow.ruleIsRegex
                                            Accessible.name: qsTr("Rule %1 regular expression mode").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "isRegex", !ruleRow.ruleIsRegex)
                                        }

                                        ToggleChip {
                                            text: "Aa"
                                            active: ruleRow.ruleCaseSensitive
                                            Accessible.name: qsTr("Rule %1 case sensitive").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "caseSensitive", !ruleRow.ruleCaseSensitive)
                                        }
                                    }

                                    RowLayout {
                                        Layout.preferredWidth: root.colColor
                                        spacing: DesignTokens.space4

                                        Rectangle {
                                            Layout.preferredWidth: 14
                                            Layout.preferredHeight: 14
                                            radius: 4
                                            color: root.isHexColor(fgField.text.trim()) ? Qt.color(fgField.text.trim()) : Qt.color("transparent")
                                            border.width: 1
                                            border.color: DesignTokens.outline
                                            Accessible.ignored: true
                                        }

                                        FieldInput {
                                            id: fgField

                                            Layout.fillWidth: true
                                            text: ruleRow.ruleFg
                                            placeholderText: qsTr("none")
                                            maximumLength: 16
                                            invalid: fgField.text.trim().length > 0 && !root.isHexColor(fgField.text.trim())
                                            Accessible.name: qsTr("Rule %1 foreground color, #RRGGBB").arg(ruleRow.index + 1)
                                            onEditingFinished: {
                                                const trimmed = fgField.text.trim().toUpperCase();
                                                if (trimmed !== ruleRow.ruleFg) {
                                                    root.setRuleField(ruleRow.index, "fgColor", trimmed);
                                                }
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.preferredWidth: root.colColor
                                        spacing: DesignTokens.space4

                                        Rectangle {
                                            Layout.preferredWidth: 14
                                            Layout.preferredHeight: 14
                                            radius: 4
                                            color: root.isHexColor(bgField.text.trim()) ? Qt.color(bgField.text.trim()) : Qt.color("transparent")
                                            border.width: 1
                                            border.color: DesignTokens.outline
                                            Accessible.ignored: true
                                        }

                                        FieldInput {
                                            id: bgField

                                            Layout.fillWidth: true
                                            text: ruleRow.ruleBg
                                            placeholderText: qsTr("none")
                                            maximumLength: 16
                                            invalid: bgField.text.trim().length > 0 && !root.isHexColor(bgField.text.trim())
                                            Accessible.name: qsTr("Rule %1 background color, #RRGGBB").arg(ruleRow.index + 1)
                                            onEditingFinished: {
                                                const trimmed = bgField.text.trim().toUpperCase();
                                                if (trimmed !== ruleRow.ruleBg) {
                                                    root.setRuleField(ruleRow.index, "bgColor", trimmed);
                                                }
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.preferredWidth: root.colActions
                                        spacing: 2

                                        IconButton {
                                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/arrow-up.svg"
                                            enabled: ruleRow.index > 0
                                            Accessible.name: qsTr("Move rule %1 up").arg(ruleRow.index + 1)
                                            onClicked: HighlightersController.moveRuleUp(ruleRow.index)
                                        }

                                        IconButton {
                                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/arrow-down.svg"
                                            enabled: ruleRow.index < root.rules.length - 1
                                            Accessible.name: qsTr("Move rule %1 down").arg(ruleRow.index + 1)
                                            onClicked: HighlightersController.moveRuleDown(ruleRow.index)
                                        }

                                        IconButton {
                                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/delete.svg"
                                            iconColor: DesignTokens.severityError
                                            Accessible.name: qsTr("Delete rule %1").arg(ruleRow.index + 1)
                                            onClicked: HighlightersController.deleteRule(ruleRow.index)
                                        }
                                    }
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: DesignTokens.outline
                                }
                            }
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: 18
                        visible: ruleList.count === 0
                        text: root.hasActiveSet ? qsTr("No rules yet. Click “+ Add Rule” to create one.") : qsTr("Create or select a rule set to edit its rules.")
                        font.family: DesignTokens.fontUi
                        font.pixelSize: DesignTokens.fontSizeBody
                        color: DesignTokens.textSecondary
                    }
                }

                // Live 4-line preview pane
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: previewColumn.implicitHeight + DesignTokens.space24
                    radius: DesignTokens.radiusMd
                    color: DesignTokens.surfaceLow
                    border.width: 1
                    border.color: DesignTokens.outline

                    ColumnLayout {
                        id: previewColumn

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: DesignTokens.space12
                        spacing: 2

                        Text {
                            id: previewHeading

                            Layout.fillWidth: true
                            Layout.bottomMargin: DesignTokens.space8
                            text: qsTr("Live 4-Line Preview (Stage 2 interactive PCRE2 limits: match=10000, depth=500, heap=4 MiB)")
                            font.family: DesignTokens.fontUi
                            font.pixelSize: DesignTokens.fontSizeLabel
                            color: DesignTokens.textSecondary
                            elide: Text.ElideRight
                            Accessible.role: Accessible.StaticText
                            Accessible.name: previewHeading.text
                        }

                        Repeater {
                            model: root.previewLines

                            delegate: Rectangle {
                                id: previewRow

                                required property var modelData
                                readonly property string baseFg: previewRow.modelData && previewRow.modelData.baseFg !== undefined && previewRow.modelData.baseFg !== null ? String(previewRow.modelData.baseFg) : ""
                                readonly property string baseBg: previewRow.modelData && previewRow.modelData.baseBg !== undefined && previewRow.modelData.baseBg !== null ? String(previewRow.modelData.baseBg) : ""
                                readonly property string plainText: previewRow.modelData && previewRow.modelData.text !== undefined && previewRow.modelData.text !== null ? String(previewRow.modelData.text) : ""
                                readonly property string richText: root.previewHtml(previewRow.modelData)

                                Layout.fillWidth: true
                                implicitHeight: DesignTokens.lineHeightMono
                                color: root.isHexColor(previewRow.baseBg) ? Qt.color(previewRow.baseBg) : Qt.color("transparent")

                                Accessible.role: Accessible.StaticText
                                Accessible.name: previewRow.plainText

                                Text {
                                    anchors.fill: parent
                                    anchors.leftMargin: 6
                                    anchors.rightMargin: 6
                                    text: previewRow.richText
                                    textFormat: Text.RichText
                                    font.family: DesignTokens.fontMono
                                    font.pixelSize: DesignTokens.fontSizeMono
                                    color: root.isHexColor(previewRow.baseFg) ? Qt.color(previewRow.baseFg) : DesignTokens.textPrimary
                                    verticalAlignment: Text.AlignVCenter
                                    elide: Text.ElideRight
                                    Accessible.ignored: true
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: newSetDialog

        title: qsTr("New Rule Set")
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: 360
        onOpened: {
            newSetNameField.text = "";
            newSetNameField.forceActiveFocus();
        }
        onAccepted: {
            const name = newSetNameField.text.trim();
            if (name.length > 0) {
                HighlightersController.addSet(name);
            }
        }

        TextField {
            id: newSetNameField

            width: parent.width
            placeholderText: qsTr("Rule set name")
            maximumLength: 64
            Accessible.name: qsTr("New rule set name")
            onAccepted: newSetDialog.accept()
        }
    }

    Dialog {
        id: renameSetDialog

        title: qsTr("Rename Rule Set")
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: 360
        onOpened: {
            renameSetNameField.text = HighlightersController.activeSetName;
            renameSetNameField.selectAll();
            renameSetNameField.forceActiveFocus();
        }
        onAccepted: {
            const name = renameSetNameField.text.trim();
            if (name.length > 0) {
                HighlightersController.renameSet(root.activeSetIndex, name);
            }
        }

        TextField {
            id: renameSetNameField

            width: parent.width
            placeholderText: qsTr("Rule set name")
            maximumLength: 64
            Accessible.name: qsTr("Renamed rule set name")
            onAccepted: renameSetDialog.accept()
        }
    }

    Dialog {
        id: deleteSetDialog

        title: qsTr("Delete Rule Set")
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: 380
        onAccepted: HighlightersController.deleteSet(root.activeSetIndex)

        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("Delete “%1” and all of its rules?").arg(HighlightersController.activeSetName)
        }
    }

    FileDialog {
        id: importDialog

        title: qsTr("Import Highlighter Rule Sets")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("JSON Files (*.json)"), qsTr("All Files (*)")]
        onAccepted: HighlightersController.importJson(importDialog.selectedFile)
    }

    FileDialog {
        id: exportDialog

        title: qsTr("Export Highlighter Rule Sets")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: [qsTr("JSON Files (*.json)"), qsTr("All Files (*)")]
        onAccepted: HighlightersController.exportJson(exportDialog.selectedFile)
    }
}
