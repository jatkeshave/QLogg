# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst_qml_ui
    tst_qml_ui.cpp
)

target_compile_definitions(tst_qml_ui
    PRIVATE
        QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        QLOGG_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/qml"
)

target_link_libraries(tst_qml_ui
    PRIVATE
        qlogg_ui
        qlogg_uiplugin
        qlogg_app
        qlogg_appplugin
        qlogg_core
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::QuickTest
        qlogg_warnings
        qlogg_sanitizers
)

add_test(
    NAME tst_qml_ui
    COMMAND tst_qml_ui -input "${CMAKE_CURRENT_SOURCE_DIR}"
)

set_tests_properties(tst_qml_ui
    PROPERTIES
        RUN_SERIAL TRUE
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QML_IMPORT_PATH=${CMAKE_BINARY_DIR}/qml"
)
