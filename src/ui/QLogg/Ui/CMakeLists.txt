# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

set_source_files_properties(DesignTokens.qml
    PROPERTIES
        QT_QML_SINGLETON_TYPE TRUE
)

qt_add_library(qlogg_ui STATIC)

qt_add_qml_module(qlogg_ui
    URI QLogg.Ui
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/qml/QLogg/Ui"
    IMPORTS
        TARGET qlogg_app
    QML_FILES
        DesignTokens.qml
        QLoggButton.qml
        QLoggIconButton.qml
        QLoggTextField.qml
        QLoggChip.qml
        QLoggPageHeader.qml
        QLoggCard.qml
        Main.qml
        NavigationRail.qml
        StatusBar.qml
        StatusBanner.qml
        JumpToLineDialog.qml
        BookmarksPopup.qml
        PlaceholderScreen.qml
        MainLogViewerScreen.qml
        PreferencesSettingsScreen.qml
        HighlightersConfigScreen.qml
        ScratchpadDecoderScreen.qml
        PredefinedFiltersScreen.qml
    RESOURCES
        assets/fonts/SpaceGrotesk-SemiBold.ttf
        assets/fonts/SpaceGrotesk-Bold.ttf
        assets/fonts/Inter-Regular.ttf
        assets/fonts/Inter-Medium.ttf
        assets/fonts/Inter-SemiBold.ttf
        assets/fonts/JetBrainsMono-Regular.ttf
        assets/fonts/JetBrainsMono-Medium.ttf
        assets/icons/logs.svg
        assets/icons/highlight.svg
        assets/icons/scratchpad.svg
        assets/icons/filters.svg
        assets/icons/settings.svg
        assets/icons/open.svg
        assets/icons/tail.svg
        assets/icons/bookmark.svg
        assets/icons/bookmark-filled.svg
        assets/icons/encoding.svg
        assets/icons/search.svg
        assets/icons/regex.svg
        assets/icons/case-sensitive.svg
        assets/icons/invert.svg
        assets/icons/or-combine.svg
        assets/icons/export.svg
        assets/icons/copy.svg
        assets/icons/paste.svg
        assets/icons/close.svg
        assets/icons/add.svg
        assets/icons/delete.svg
        assets/icons/arrow-up.svg
        assets/icons/arrow-down.svg
        assets/icons/warning.svg
        assets/icons/archive.svg
        assets/icons/save.svg
        assets/icons/check.svg
        assets/icons/star-filled.svg
        assets/icons/speed.svg
        assets/icons/typography.svg
        assets/icons/keyboard.svg
        assets/icons/info.svg
        assets/icons/edit.svg
        assets/icons/wrap.svg
        assets/icons/contrast.svg
)

target_link_libraries(qlogg_ui
    PRIVATE
        qlogg_app
        qlogg_appplugin
)
