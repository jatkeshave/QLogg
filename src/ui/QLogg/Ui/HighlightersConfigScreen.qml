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
    readonly property int appliedSetIndex: ApplicationController.activeHighlighterIndex
    readonly property bool hasActiveSet: root.activeSetIndex >= 0 && root.activeSetIndex < root.ruleSets.length

    // Rule table column widths (px)
    readonly property int colOrder: 34
    readonly property int colEnabled: 46
    readonly property int colScope: 92
    readonly property int colMode: 72
    readonly property int colColor: 108
    readonly property int colPreview: 76
    readonly property int colActions: 92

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

    component HeaderCell: Text {
        font.family: DesignTokens.fontUi
        font.pixelSize: DesignTokens.fontSizeLabel
        font.weight: Font.Medium
        color: DesignTokens.textSecondary
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    component StyledDialog: Dialog {
        id: dlgRoot

        modal: true
        anchors.centerIn: Overlay.overlay
        padding: DesignTokens.space20
        width: 380

        background: Rectangle {
            radius: DesignTokens.radiusLg
            color: DesignTokens.surfaceLowest
            border.width: 1
            border.color: DesignTokens.outline
        }

        header: Item {
            implicitHeight: dlgHeading.implicitHeight + DesignTokens.space24

            Text {
                id: dlgHeading

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: DesignTokens.space20
                anchors.rightMargin: DesignTokens.space20
                anchors.bottomMargin: DesignTokens.space8
                text: dlgRoot.title
                font.family: DesignTokens.fontDisplay
                font.pixelSize: DesignTokens.fontSizeTitleLg
                font.weight: DesignTokens.fontWeightTitle
                color: DesignTokens.textPrimary
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Full-width Stitch page header
        QLoggPageHeader {
            Layout.fillWidth: true
            title: qsTr("Highlighters Configuration")
            subtitle: qsTr("Define ordered regex and substring color rules applied across log buffers and search results.")

            QLoggButton {
                text: qsTr("Import JSON")
                variant: "outlined"
                iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/open.svg"
                Accessible.name: qsTr("Import rule sets from a JSON file up to 1 MiB")
                onClicked: importDialog.open()
            }

            QLoggButton {
                text: qsTr("Export JSON")
                variant: "outlined"
                iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/export.svg"
                enabled: root.ruleSets.length > 0
                Accessible.name: qsTr("Export rule sets to a JSON file")
                onClicked: exportDialog.open()
            }

            QLoggButton {
                text: qsTr("Apply to logs")
                variant: "secondary"
                iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/check.svg"
                visible: root.hasActiveSet && root.activeSetIndex !== root.appliedSetIndex
                Accessible.name: qsTr("Apply the selected rule set to open log tabs")
                onClicked: {
                    root.forceActiveFocus();
                    if (!HighlightersController.dirty || HighlightersController.saveRuleSet()) {
                        ApplicationController.setActiveHighlighterIndex(root.activeSetIndex);
                    }
                }
            }

            QLoggButton {
                text: qsTr("Save & apply")
                variant: "primary"
                iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/save.svg"
                enabled: root.hasActiveSet
                Accessible.name: qsTr("Save and apply the rule set to open tabs")
                onClicked: {
                    root.forceActiveFocus();
                    if (HighlightersController.saveRuleSet()) {
                        ApplicationController.setActiveHighlighterIndex(root.activeSetIndex);
                    }
                }
            }
        }

        StatusBanner {
            Layout.fillWidth: true
            severity: "error"
            message: HighlightersController.validationError
            dismissible: true
            onDismissed: HighlightersController.clearValidationError()
        }

        // Content Grid: 280px Rule Sets Sidebar + Rules Editor & Live Preview
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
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

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: DesignTokens.space8

                        Text {
                            id: ruleSetsHeading

                            Layout.fillWidth: true
                            text: qsTr("Rule sets")
                            font.family: DesignTokens.fontUi
                            font.pixelSize: DesignTokens.fontSizeTitleMd
                            font.weight: Font.DemiBold
                            color: DesignTokens.textPrimary
                            Accessible.role: Accessible.StaticText
                            Accessible.name: ruleSetsHeading.text
                        }

                        QLoggButton {
                            text: qsTr("New set")
                            variant: "ghost"
                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/add.svg"
                            hasIconTint: root.ruleSets.length < HighlightersController.maxRuleSets
                            iconTint: DesignTokens.primary
                            compact: true
                            enabled: root.ruleSets.length < HighlightersController.maxRuleSets
                            Accessible.name: qsTr("Create a new highlighter rule set")
                            onClicked: newSetDialog.open()
                        }
                    }

                    ListView {
                        id: setList

                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: DesignTokens.space8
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
                            readonly property bool isApplied: setItem.index === root.appliedSetIndex

                            width: setList.width
                            height: 58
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
                                color: setMouse.containsMouse && !setItem.isSelected ? DesignTokens.surfaceBase : DesignTokens.surfaceLowest
                                border.width: setItem.isSelected || setItem.activeFocus ? 2 : 1
                                border.color: setItem.isSelected || setItem.activeFocus ? DesignTokens.primary : DesignTokens.outline
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: DesignTokens.space12
                                anchors.rightMargin: DesignTokens.space12
                                spacing: DesignTokens.space8

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2

                                    Text {
                                        Layout.fillWidth: true
                                        text: setItem.setName
                                        font.family: DesignTokens.fontUi
                                        font.pixelSize: DesignTokens.fontSizeBody
                                        font.weight: Font.Medium
                                        color: DesignTokens.textPrimary
                                        elide: Text.ElideRight
                                        Accessible.ignored: true
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: setItem.isApplied ? qsTr("%1 / %2 rules · Applied").arg(setItem.ruleCount).arg(HighlightersController.maxRulesPerSet) : qsTr("%1 / %2 rules").arg(setItem.ruleCount).arg(HighlightersController.maxRulesPerSet)
                                        font.family: DesignTokens.fontUi
                                        font.pixelSize: 11
                                        color: setItem.isApplied ? DesignTokens.primary : DesignTokens.textSecondary
                                        elide: Text.ElideRight
                                        Accessible.ignored: true
                                    }
                                }

                                Item {
                                    visible: setItem.isApplied
                                    Layout.preferredWidth: 18
                                    Layout.preferredHeight: 18

                                    Image {
                                        id: activeCheckImg

                                        anchors.fill: parent
                                        source: "qrc:/qt/qml/QLogg/Ui/assets/icons/check.svg"
                                        sourceSize: Qt.size(18, 18)
                                        visible: false
                                        Accessible.ignored: true
                                    }

                                    MultiEffect {
                                        anchors.fill: activeCheckImg
                                        source: activeCheckImg
                                        colorization: 1.0
                                        colorizationColor: DesignTokens.primary
                                        Accessible.ignored: true
                                    }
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

                    // Stitch evaluation note box
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: noteText.implicitHeight + DesignTokens.space24
                        radius: DesignTokens.radiusMd
                        color: DesignTokens.surfaceBase
                        border.width: 1
                        border.color: DesignTokens.outline

                        Text {
                            id: noteText

                            anchors.fill: parent
                            anchors.margins: DesignTokens.space12
                            text: qsTr("First matching Line rule highlights the whole line (matches anywhere in the line). Span rules apply top-to-bottom (later spans win). Max %1 sets · %2 rules/set · %3 B/pattern · 1 MiB JSON cap.").arg(HighlightersController.maxRuleSets).arg(HighlightersController.maxRulesPerSet).arg(HighlightersController.maxPatternBytes)
                            font.family: DesignTokens.fontUi
                            font.pixelSize: DesignTokens.fontSizeLabel
                            color: DesignTokens.textSecondary
                            wrapMode: Text.WordWrap
                        }
                    }

                    QLoggButton {
                        Layout.fillWidth: true
                        text: qsTr("Delete rule set")
                        variant: "danger"
                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/delete.svg"
                        compact: true
                        enabled: root.hasActiveSet
                        Accessible.name: qsTr("Delete the selected rule set")
                        onClicked: deleteSetDialog.open()
                    }
                }
            }

            // Right-hand rules editor + live preview pane
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: DesignTokens.space24
                spacing: DesignTokens.space20

                // Active set sub-header
                RowLayout {
                    Layout.fillWidth: true
                    spacing: DesignTokens.space8

                    Text {
                        id: activeSetHeading

                        Layout.fillWidth: true
                        text: root.hasActiveSet ? qsTr("Rules in “%1”").arg(HighlightersController.activeSetName) : qsTr("No rule set selected")
                        font.family: DesignTokens.fontDisplay
                        font.pixelSize: DesignTokens.fontSizeTitleLg
                        font.weight: DesignTokens.fontWeightTitle
                        color: DesignTokens.textPrimary
                        elide: Text.ElideRight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: activeSetHeading.text
                    }

                    QLoggChip {
                        visible: HighlightersController.dirty
                        pill: true
                        tone: "warn"
                        text: qsTr("Unsaved changes")
                    }

                    QLoggButton {
                        text: qsTr("Rename")
                        variant: "outlined"
                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/edit.svg"
                        compact: true
                        enabled: root.hasActiveSet
                        Accessible.name: qsTr("Rename the selected rule set")
                        onClicked: renameSetDialog.open()
                    }

                    QLoggButton {
                        text: qsTr("Add rule")
                        variant: "secondary"
                        iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/add.svg"
                        compact: true
                        enabled: root.hasActiveSet && root.rules.length < HighlightersController.maxRulesPerSet
                        Accessible.name: qsTr("Add a highlighter rule")
                        onClicked: HighlightersController.addRule()
                    }
                }

                // Ordered rule table inside QLoggCard
                QLoggCard {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 180
                    cardPadding: 0
                    clip: true

                    // Table header
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 38
                        color: DesignTokens.surfaceLow

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: DesignTokens.space16
                            anchors.rightMargin: DesignTokens.space16
                            spacing: DesignTokens.space8

                            HeaderCell {
                                Layout.preferredWidth: root.colOrder
                                text: "#"
                            }

                            HeaderCell {
                                Layout.preferredWidth: root.colEnabled
                                text: qsTr("On")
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
                                Layout.preferredWidth: root.colPreview
                                text: qsTr("Token")
                            }

                            HeaderCell {
                                Layout.preferredWidth: root.colActions
                                text: qsTr("Order")
                                horizontalAlignment: Text.AlignRight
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

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: ruleList

                            anchors.fill: parent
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
                                height: 50
                                color: ruleRow.index % 2 === 0 ? DesignTokens.surfaceLowest : DesignTokens.surfaceLow

                                Accessible.role: Accessible.Row
                                Accessible.name: qsTr("Rule %1: %2").arg(ruleRow.index + 1).arg(ruleRow.rulePattern)

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: DesignTokens.space16
                                    anchors.rightMargin: DesignTokens.space16
                                    spacing: DesignTokens.space8

                                    Text {
                                        Layout.preferredWidth: root.colOrder
                                        text: String(ruleRow.index + 1)
                                        font.family: DesignTokens.fontMono
                                        font.pixelSize: DesignTokens.fontSizeMonoSm
                                        color: DesignTokens.textSecondary
                                        Accessible.ignored: true
                                    }

                                    Item {
                                        Layout.preferredWidth: root.colEnabled
                                        Layout.fillHeight: true

                                        QLoggChip {
                                            anchors.verticalCenter: parent.verticalCenter
                                            interactive: true
                                            text: ruleRow.ruleEnabled ? qsTr("On") : qsTr("Off")
                                            tone: "primary"
                                            active: ruleRow.ruleEnabled
                                            Accessible.name: qsTr("Rule %1 enabled").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "enabled", !ruleRow.ruleEnabled)
                                        }
                                    }

                                    RowLayout {
                                        Layout.preferredWidth: root.colScope
                                        spacing: 2

                                        QLoggChip {
                                            interactive: true
                                            text: qsTr("Line")
                                            tone: "secondary"
                                            active: ruleRow.ruleScope === "WholeLine"
                                            Accessible.name: qsTr("Rule %1 scope: whole line").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "scope", "WholeLine")
                                        }

                                        QLoggChip {
                                            interactive: true
                                            text: qsTr("Span")
                                            tone: "secondary"
                                            active: ruleRow.ruleScope === "MatchSpan"
                                            Accessible.name: qsTr("Rule %1 scope: match span").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "scope", "MatchSpan")
                                        }
                                    }

                                    QLoggTextField {
                                        id: patternField

                                        Layout.fillWidth: true
                                        Layout.preferredWidth: 0
                                        Layout.minimumWidth: 120
                                        compact: true
                                        monospace: true
                                        text: ruleRow.rulePattern
                                        maximumLength: HighlightersController.maxPatternBytes
                                        placeholderText: ruleRow.ruleIsRegex ? qsTr("Regular expression") : qsTr("Substring")
                                        invalid: patternField.text.length === 0
                                        Accessible.name: qsTr("Rule %1 pattern").arg(ruleRow.index + 1)
                                        onTextEdited: {
                                            if (patternField.text !== ruleRow.rulePattern) {
                                                root.setRuleField(ruleRow.index, "pattern", patternField.text);
                                            }
                                        }
                                        onEditingFinished: {
                                            if (patternField.text !== ruleRow.rulePattern) {
                                                root.setRuleField(ruleRow.index, "pattern", patternField.text);
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.preferredWidth: root.colMode
                                        spacing: 2

                                        QLoggChip {
                                            interactive: true
                                            monospace: true
                                            text: ".*"
                                            tone: "primary"
                                            active: ruleRow.ruleIsRegex
                                            Accessible.name: qsTr("Rule %1 regular expression mode").arg(ruleRow.index + 1)
                                            onClicked: root.setRuleField(ruleRow.index, "isRegex", !ruleRow.ruleIsRegex)
                                        }

                                        QLoggChip {
                                            interactive: true
                                            monospace: true
                                            text: "Aa"
                                            tone: "primary"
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

                                        QLoggTextField {
                                            id: fgField

                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 0
                                            compact: true
                                            monospace: true
                                            text: ruleRow.ruleFg
                                            placeholderText: qsTr("none")
                                            maximumLength: 16
                                            invalid: fgField.text.trim().length > 0 && !root.isHexColor(fgField.text.trim())
                                            Accessible.name: qsTr("Rule %1 foreground color, #RRGGBB").arg(ruleRow.index + 1)
                                            onTextEdited: {
                                                const trimmed = fgField.text.trim().toUpperCase();
                                                if ((trimmed.length === 0 || root.isHexColor(trimmed)) && trimmed !== ruleRow.ruleFg) {
                                                    root.setRuleField(ruleRow.index, "fgColor", trimmed);
                                                }
                                            }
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

                                        QLoggTextField {
                                            id: bgField

                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 0
                                            compact: true
                                            monospace: true
                                            text: ruleRow.ruleBg
                                            placeholderText: qsTr("none")
                                            maximumLength: 16
                                            invalid: bgField.text.trim().length > 0 && !root.isHexColor(bgField.text.trim())
                                            Accessible.name: qsTr("Rule %1 background color, #RRGGBB").arg(ruleRow.index + 1)
                                            onTextEdited: {
                                                const trimmed = bgField.text.trim().toUpperCase();
                                                if ((trimmed.length === 0 || root.isHexColor(trimmed)) && trimmed !== ruleRow.ruleBg) {
                                                    root.setRuleField(ruleRow.index, "bgColor", trimmed);
                                                }
                                            }
                                            onEditingFinished: {
                                                const trimmed = bgField.text.trim().toUpperCase();
                                                if (trimmed !== ruleRow.ruleBg) {
                                                    root.setRuleField(ruleRow.index, "bgColor", trimmed);
                                                }
                                            }
                                        }
                                    }

                                    // Stitch live token preview pill
                                    Item {
                                        Layout.preferredWidth: root.colPreview
                                        Layout.fillHeight: true

                                        Rectangle {
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: parent.width
                                            height: 24
                                            radius: DesignTokens.radiusSm
                                            color: root.isHexColor(bgField.text.trim()) ? Qt.color(bgField.text.trim()) : DesignTokens.surfaceBase
                                            border.width: 1
                                            border.color: DesignTokens.outline

                                            Text {
                                                anchors.fill: parent
                                                anchors.leftMargin: 6
                                                anchors.rightMargin: 6
                                                text: qsTr("Sample")
                                                font.family: DesignTokens.fontMono
                                                font.pixelSize: 11
                                                font.weight: Font.Medium
                                                color: root.isHexColor(fgField.text.trim()) ? Qt.color(fgField.text.trim()) : DesignTokens.textPrimary
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                                elide: Text.ElideRight
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.preferredWidth: root.colActions
                                        spacing: 2

                                        Item {
                                            Layout.fillWidth: true
                                        }

                                        QLoggIconButton {
                                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/arrow-up.svg"
                                            iconSize: 16
                                            enabled: ruleRow.index > 0
                                            Accessible.name: qsTr("Move rule %1 up").arg(ruleRow.index + 1)
                                            onClicked: HighlightersController.moveRuleUp(ruleRow.index)
                                        }

                                        QLoggIconButton {
                                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/arrow-down.svg"
                                            iconSize: 16
                                            enabled: ruleRow.index < root.rules.length - 1
                                            Accessible.name: qsTr("Move rule %1 down").arg(ruleRow.index + 1)
                                            onClicked: HighlightersController.moveRuleDown(ruleRow.index)
                                        }

                                        QLoggIconButton {
                                            iconSource: "qrc:/qt/qml/QLogg/Ui/assets/icons/delete.svg"
                                            iconSize: 16
                                            iconColor: DesignTokens.severityError
                                            destructiveHover: true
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

                        Text {
                            anchors.centerIn: parent
                            visible: ruleList.count === 0
                            text: root.hasActiveSet ? qsTr("No rules yet. Click “Add rule” to create one.") : qsTr("Create or select a rule set to edit its rules.")
                            font.family: DesignTokens.fontUi
                            font.pixelSize: DesignTokens.fontSizeBody
                            color: DesignTokens.textSecondary
                        }
                    }
                }

                // Live 4-line preview inside QLoggCard
                QLoggCard {
                    Layout.fillWidth: true
                    title: qsTr("Live preview")
                    cardPadding: DesignTokens.space16

                    headerTrailing: Text {
                        text: qsTr("Interactive PCRE2 limits: 10k match · 500 depth · 4 MiB")
                        font.family: DesignTokens.fontMono
                        font.pixelSize: 11
                        color: DesignTokens.textSecondary
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4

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
                                implicitHeight: DesignTokens.lineHeightMono + 4
                                radius: DesignTokens.radiusSm
                                color: root.isHexColor(previewRow.baseBg) ? Qt.color(previewRow.baseBg) : DesignTokens.surfaceLow

                                Accessible.role: Accessible.StaticText
                                Accessible.name: previewRow.plainText

                                Text {
                                    anchors.fill: parent
                                    anchors.leftMargin: DesignTokens.space8
                                    anchors.rightMargin: DesignTokens.space8
                                    text: previewRow.richText
                                    textFormat: Text.RichText
                                    font.family: DesignTokens.fontMono
                                    font.pixelSize: DesignTokens.fontSizeMonoSm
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

    StyledDialog {
        id: newSetDialog

        title: qsTr("New Rule Set")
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

        ColumnLayout {
            width: parent.width
            spacing: DesignTokens.space16

            QLoggTextField {
                id: newSetNameField

                Layout.fillWidth: true
                placeholderText: qsTr("Rule set name")
                maximumLength: 64
                Accessible.name: qsTr("New rule set name")
                onAccepted: newSetDialog.accept()
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: DesignTokens.space8

                Item {
                    Layout.fillWidth: true
                }

                QLoggButton {
                    text: qsTr("Cancel")
                    variant: "outlined"
                    onClicked: newSetDialog.reject()
                }

                QLoggButton {
                    text: qsTr("Create")
                    variant: "primary"
                    onClicked: newSetDialog.accept()
                }
            }
        }
    }

    StyledDialog {
        id: renameSetDialog

        title: qsTr("Rename Rule Set")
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

        ColumnLayout {
            width: parent.width
            spacing: DesignTokens.space16

            QLoggTextField {
                id: renameSetNameField

                Layout.fillWidth: true
                placeholderText: qsTr("Rule set name")
                maximumLength: 64
                Accessible.name: qsTr("Renamed rule set name")
                onAccepted: renameSetDialog.accept()
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: DesignTokens.space8

                Item {
                    Layout.fillWidth: true
                }

                QLoggButton {
                    text: qsTr("Cancel")
                    variant: "outlined"
                    onClicked: renameSetDialog.reject()
                }

                QLoggButton {
                    text: qsTr("Rename")
                    variant: "primary"
                    onClicked: renameSetDialog.accept()
                }
            }
        }
    }

    StyledDialog {
        id: deleteSetDialog

        title: qsTr("Delete Rule Set")
        onAccepted: HighlightersController.deleteSet(root.activeSetIndex)

        ColumnLayout {
            width: parent.width
            spacing: DesignTokens.space16

            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.family: DesignTokens.fontUi
                font.pixelSize: DesignTokens.fontSizeBody
                color: DesignTokens.textPrimary
                text: qsTr("Delete “%1” and all of its rules?").arg(HighlightersController.activeSetName)
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: DesignTokens.space8

                Item {
                    Layout.fillWidth: true
                }

                QLoggButton {
                    text: qsTr("Cancel")
                    variant: "outlined"
                    onClicked: deleteSetDialog.reject()
                }

                QLoggButton {
                    text: qsTr("Delete")
                    variant: "danger"
                    onClicked: deleteSetDialog.accept()
                }
            }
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
