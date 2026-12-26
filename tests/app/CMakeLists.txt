# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst_single_instance_ipc
    tst_single_instance_ipc.cpp
)

target_link_libraries(tst_single_instance_ipc
    PRIVATE
        qlogg_app
        qlogg_appplugin
        Qt6::Core
        Qt6::Network
        Qt6::Test
        qlogg_warnings
        qlogg_sanitizers
)

add_test(
    NAME tst_single_instance_ipc
    COMMAND tst_single_instance_ipc
)

qt_add_executable(tst_log_viewport_64bit
    tst_log_viewport_64bit.cpp
)

target_link_libraries(tst_log_viewport_64bit
    PRIVATE
        qlogg_app
        qlogg_appplugin
        qlogg_core
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
        Qt6::Test
        qlogg_warnings
        qlogg_sanitizers
)

add_test(
    NAME tst_log_viewport_64bit
    COMMAND tst_log_viewport_64bit
)

qt_add_executable(tst_config_store
    tst_config_store.cpp
)

target_link_libraries(tst_config_store
    PRIVATE
        qlogg_app
        qlogg_appplugin
        qlogg_core
        Qt6::Core
        Qt6::Test
        qlogg_warnings
        qlogg_sanitizers
)

add_test(
    NAME tst_config_store
    COMMAND tst_config_store
)

qt_add_executable(tst_controllers_and_diagnostics
    tst_controllers_and_diagnostics.cpp
)

target_link_libraries(tst_controllers_and_diagnostics
    PRIVATE
        qlogg_app
        qlogg_appplugin
        qlogg_core
        Qt6::Core
        Qt6::Gui
        Qt6::Test
        qlogg_warnings
        qlogg_sanitizers
)

add_test(
    NAME tst_controllers_and_diagnostics
    COMMAND tst_controllers_and_diagnostics
)

qt_add_executable(tst_app_power_workflows
    tst_app_power_workflows.cpp
)

target_compile_definitions(tst_app_power_workflows
    PRIVATE
        QLOGG_TEST_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures"
)

target_link_libraries(tst_app_power_workflows
    PRIVATE
        qlogg_app
        qlogg_appplugin
        qlogg_core
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
        Qt6::Test
        qlogg_warnings
        qlogg_sanitizers
)

add_test(
    NAME tst_app_power_workflows
    COMMAND tst_app_power_workflows
)

set_tests_properties(
    tst_single_instance_ipc
    tst_log_viewport_64bit
    tst_config_store
    tst_controllers_and_diagnostics
    tst_app_power_workflows
    PROPERTIES
        RUN_SERIAL TRUE
)
