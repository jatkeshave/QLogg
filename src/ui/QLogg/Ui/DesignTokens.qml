// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

pragma Singleton
import QtQuick

QtObject {
    id: root

    property bool isDark: true

    // Surface and container tokens (Stitch QLogg — Material 3)
    readonly property color surface: root.isDark ? "#031427" : "#F8F9FF"
    readonly property color surfaceLowest: root.isDark ? "#000F21" : "#FFFFFF"
    readonly property color surfaceLow: root.isDark ? "#0B1C30" : "#EFF4FF"
    readonly property color surfaceBase: root.isDark ? "#102034" : "#E5EEFF"
    readonly property color surfaceHigh: root.isDark ? "#1B2B3F" : "#DCE9FF"
    readonly property color surfaceHighest: root.isDark ? "#26364A" : "#D3E4FE"
    readonly property color surfaceVariant: root.isDark ? "#5B403D" : "#FFDAD6"

    // Brand and accent tokens
    readonly property color primary: root.isDark ? "#FFB4AB" : "#93000B"
    readonly property color onPrimary: root.isDark ? "#690005" : "#FFFFFF"
    readonly property color primaryContainer: "#B91C1C"
    readonly property color primaryContainerFg: "#FFCDC7"
    readonly property color secondary: root.isDark ? "#94CCFF" : "#006399"
    readonly property color onSecondary: root.isDark ? "#003352" : "#FFFFFF"
    readonly property color secondaryContainer: root.isDark ? "#0168A0" : "#7BC2FF"
    readonly property color secondaryContainerFg: root.isDark ? "#C9E3FF" : "#004F7B"
    readonly property color tertiary: root.isDark ? "#A0CAFF" : "#00497F"

    // Error and success container tokens
    readonly property color error: root.isDark ? "#FFB4AB" : "#BA1A1A"
    readonly property color errorFg: root.isDark ? "#690005" : "#FFFFFF"
    readonly property color errorContainer: root.isDark ? "#93000A" : "#FFDAD6"
    readonly property color errorContainerFg: root.isDark ? "#FFDAD6" : "#93000A"
    readonly property color successContainer: root.isDark ? "#052E16" : "#DCFCE7"
    readonly property color successContainerFg: root.isDark ? "#86EFAC" : "#14532D"

    // Text and outline tokens
    readonly property color textPrimary: root.isDark ? "#D3E4FE" : "#0B1C30"
    readonly property color textSecondary: root.isDark ? "#9FB3CC" : "#5B403D"
    readonly property color outline: root.isDark ? "#2A3E58" : "#D6C2BF"

    // Log severity tokens
    readonly property color severityError: root.isDark ? "#FCA5A5" : "#B91C1C"
    readonly property color severityWarn: root.isDark ? "#FCD34D" : "#B45309"
    readonly property color severityInfo: root.isDark ? "#7DD3FC" : "#0369A1"
    readonly property color severityDebug: root.isDark ? "#94A3B8" : "#6B7280"

    // Search match highlight tokens
    readonly property color matchHighlightBg: root.isDark ? "#854D0E" : "#FEF08A"
    readonly property color matchHighlightFg: root.isDark ? "#FEF9C3" : "#422006"

    // StatusBanner tokens
    readonly property color bannerInfoBg: root.isDark ? "#082F49" : "#E0F2FE"
    readonly property color bannerInfoFg: root.isDark ? "#BAE6FD" : "#0C4A6E"
    readonly property color bannerWarnBg: root.isDark ? "#451A03" : "#FEF3C7"
    readonly property color bannerWarnFg: root.isDark ? "#FDE68A" : "#78350F"
    readonly property color bannerErrorBg: root.isDark ? "#450A0A" : "#FEE2E2"
    readonly property color bannerErrorFg: root.isDark ? "#FECACA" : "#7F1D1D"

    // NavigationRail LIVE badge tokens
    readonly property color liveBadgeBg: root.isDark ? "#4ADE80" : "#15803D"
    readonly property color liveBadgeFg: root.isDark ? "#052E16" : "#FFFFFF"

    // Font families (bundled OFL-1.1 with CJK fallback registered in main.cpp)
    readonly property string fontDisplay: "Space Grotesk"
    readonly property string fontUi: "Inter"
    readonly property string fontMono: "JetBrains Mono"

    // Typography scale (size px / line-height px / weight)
    readonly property int fontSizeDisplay: 24
    readonly property int lineHeightDisplay: 32
    readonly property int fontWeightDisplay: Font.DemiBold

    readonly property int fontSizeHeadlineMd: 20
    readonly property int fontSizeHeadline: 18
    readonly property int lineHeightHeadline: 24
    readonly property int fontWeightHeadline: Font.DemiBold

    readonly property int fontSizeTitleLg: 16
    readonly property int fontSizeTitle: 15
    readonly property int fontSizeTitleMd: 14
    readonly property int lineHeightTitle: 20
    readonly property int fontWeightTitle: Font.DemiBold

    readonly property int fontSizeBody: 13
    readonly property int lineHeightBody: 18
    readonly property int fontWeightBody: Font.Normal

    readonly property int fontSizeLabel: 12
    readonly property int lineHeightLabel: 16
    readonly property int fontWeightLabel: Font.Medium

    readonly property int fontSizeMono: 13
    readonly property int fontSizeMonoSm: 12
    readonly property int lineHeightMono: 20
    readonly property int fontWeightMono: Font.Normal

    // Spacing scale
    readonly property int space4: 4
    readonly property int space8: 8
    readonly property int space12: 12
    readonly property int space16: 16
    readonly property int space20: 20
    readonly property int space24: 24
    readonly property int space32: 32

    // Layout metrics
    readonly property int railWidth: 64
    readonly property int statusBarHeight: 28
    readonly property int overviewBarWidth: 24

    // Shape radii
    readonly property int radiusSm: 6
    readonly property int radiusMd: 12
    readonly property int radiusLg: 20
    readonly property int radiusXl: 24
    readonly property int radiusPill: 9999

    // Motion durations (ms)
    readonly property int motionFast: 100
    readonly property int motionBase: 150
    readonly property int motionSlow: 200
}
