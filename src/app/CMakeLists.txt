# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

qt_add_library(qlogg_app STATIC)

qt_add_qml_module(qlogg_app
    URI QLogg.App
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/qml/QLogg/App"
    DEPENDENCIES
        QtQuick
    SOURCES
        AppConfig.h
        ApplicationController.h
        ApplicationController.cpp
        ConfigStore.h
        ConfigStore.cpp
        DiagnosticsReporter.h
        DiagnosticsReporter.cpp
        HighlightersController.h
        HighlightersController.cpp
        LoggingCategories.h
        LoggingCategories.cpp
        LogTabController.h
        LogTabController.cpp
        LogViewportItem.h
        LogViewportItem.cpp
        MatchOverviewBarItem.h
        MatchOverviewBarItem.cpp
        PredefinedFiltersController.h
        PredefinedFiltersController.cpp
        PreferencesController.h
        PreferencesController.cpp
        QtTextDecoder.h
        QtTextDecoder.cpp
        ScratchpadPipelineController.h
        ScratchpadPipelineController.cpp
        SearchController.h
        SearchController.cpp
        SingleInstanceService.h
        SingleInstanceService.cpp
        StreamingJsonFormatter.h
        StreamingJsonFormatter.cpp
)

target_compile_definitions(qlogg_app
    PRIVATE
        PCRE2_CODE_UNIT_WIDTH=8
)

target_include_directories(qlogg_app
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "$<TARGET_PROPERTY:qlogg_core,INTERFACE_INCLUDE_DIRECTORIES>"
)

target_link_libraries(qlogg_app
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::QuickDialogs2
        Qt6::QmlIntegration
        Qt6::Svg
        Qt6::Network
    PRIVATE
        qlogg_core
        PkgConfig::PCRE2_8
        qlogg_warnings
        qlogg_sanitizers
)
